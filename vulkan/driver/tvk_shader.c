/*
 * Shaders: SPIR-V → NIR (runtime de Mesa) → código máquina de Tesla con el compilador codegen de nouveau
 * (nv50_ir, el mismo que usa el driver OpenGL nv50). Cálculo, vértices y fragmentos.
 *
 * Recursos en Tesla (no hay direcciones de 64 bits en los shaders):
 *  - SSBO → ranuras de memoria global g[0..14] (GLOBAL(i) del objeto de cálculo)
 *  - UBO  → buffers de constantes c1..c14
 *  - constantes de empuje → c0 (buffer PCP, se rellena con CB_DATA en cada dispatch)
 *  - c15 = AUX (lo usa el compilador: tamaños de buffers, dirección para las barreras de memoria)
 * SPDX-License-Identifier: MIT
 */
#include "util/os_time.h"
#include <stdarg.h>
#include <stdio.h>
#ifdef __APPLE__
#include <syslog.h>
#endif
#include "tvk_private.h"

#include <string.h>

#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "compiler/nir/nir_control_flow.h"
#include "compiler/spirv/nir_spirv.h"
#include "c11/threads.h"
#include "codegen/nv50_ir_driver.h"
#include "nv50/nv50_3d.xml.h"
#include "pipe/p_shader_tokens.h"
#include "tgsi/tgsi_from_mesa.h"
#include "compiler/nir/nir_xfb_info.h"
#include "util/blob.h"
#include "util/format/u_format.h"
#include "util/log.h"
#include "util/mesa-blake3.h"
#include "util/u_atomic.h"
#include "util/u_math.h"
#include "vk_alloc.h"
#include "vk_nir.h"
#include "vk_pipeline.h"
#include "vk_graphics_state.h"

static struct nir_shader_compiler_options tvk_nir_opts[MESA_SHADER_STAGES];
static int tvk_opts_chipset;

/* The watch layer brackets synchronous pipeline creation on this thread.
 * No logging or malloc statistics in an ordinary build of the layer. */
typedef void (*tvk_watch_callback)(const char *, unsigned);
static __thread tvk_watch_callback tvk_watch;
/* A watch build of the layer registered once. Draws happen outside any compile, on any thread. */
static bool tvk_watching;
static void tvk_watch_facts(const struct vk_shader *vk);

__attribute__((visibility("default"))) tvk_watch_callback
tvk_MetalWatchShader1(tvk_watch_callback callback)
{
   tvk_watch_callback previous = tvk_watch;
   tvk_watch = callback;
   tvk_watching |= callback != NULL;
   return previous;
}

static void
tvk_init_nir_options(void)
{
   for (unsigned st = 0; st < MESA_SHADER_STAGES; st++) {
      tvk_nir_opts[st] = *nv50_ir_nir_shader_compiler_options(tvk_opts_chipset, st);
      tvk_nir_opts[st].lower_int64_options = ~0;
      /* el MUL alto que expande el codegen de nv50 (con multiplicaciones de 16 bits) pierde acarreos: umul_high e
       * imul_high los baja nir_lower_alu (los usan la multiplicación de 64 bits y umulExtended/imulExtended) */
      tvk_nir_opts[st].lower_mul_high = true;
      /* las E/S indirectas de arrays compactos (gl_ClipDistance[i] en un bucle) el codegen las cuenta en ranuras vec4
       * y no en componentes: sin esto nir_lower_indirect_derefs_to_if_else_trees se las salta */
      tvk_nir_opts[st].support_indirect_inputs = 0;
      tvk_nir_opts[st].support_indirect_outputs = 0;
      /* (la negación entera suelta de nv50 es un CVT que satura: −INT_MIN da INT_MAX. No tiene arreglo aquí:
       * el codegen no conoce isub y su nir_opt_algebraic vuelve a crear ineg, p. ej. de x · −1) */
   }
}

static const struct nir_shader_compiler_options *
tvk_get_nir_options(struct vk_physical_device *vk_pdev, mesa_shader_stage stage,
                    const struct vk_pipeline_robustness_state *rs)
{
   struct tvk_physical_device *pdev = container_of(vk_pdev, struct tvk_physical_device, vk);
   /* las del codegen, pero con todo lo de 64 bits bajado a 32 (shaderInt64: tvk_lower_nir llama a
    * nir_lower_int64; el codegen no lo hace, en OpenGL lo hacía el frontend). Todos los Tesla dan las mismas. */
   static once_flag once = ONCE_FLAG_INIT;
   tvk_opts_chipset = pdev->chipset;
   call_once(&once, tvk_init_nir_options);
   return &tvk_nir_opts[stage];
}

static struct spirv_to_nir_options
tvk_get_spirv_options(struct vk_physical_device *vk_pdev, mesa_shader_stage stage,
                      const struct vk_pipeline_robustness_state *rs)
{
   if (tvk_watch) tvk_watch("spirv-to-nir", stage);
   return (struct spirv_to_nir_options) {
      .environment = NIR_SPIRV_VULKAN,
      .ubo_addr_format = nir_address_format_32bit_index_offset,
      .ssbo_addr_format = nir_address_format_32bit_index_offset,
      .phys_ssbo_addr_format = nir_address_format_64bit_global,
      .push_const_addr_format = nir_address_format_32bit_offset,
      .shared_addr_format = nir_address_format_32bit_offset,
      .min_ubo_alignment = 256,
      .min_ssbo_alignment = 256,
   };
}

/* Invocaciones del GS: el hardware no las tiene. El cuerpo va en un bucle de N vueltas (gl_InvocationID = vuelta)
 * con un EndPrimitive al final de cada una; así se conserva el orden (primitiva, invocación). */
static bool
tvk_lower_gs_invocations(nir_shader *nir)
{
   const unsigned n = nir->info.gs.invocations;
   nir_function_impl *impl = nir_shader_get_entrypoint(nir);
   if (n <= 1) {
      /* una sola invocación: gl_InvocationID = 0 (el codegen no tiene registro para leerlo) */
      bool progress = false;
      nir_foreach_block(block, impl) {
         nir_foreach_instr_safe(instr, block) {
            if (instr->type != nir_instr_type_intrinsic ||
                nir_instr_as_intrinsic(instr)->intrinsic != nir_intrinsic_load_invocation_id)
               continue;
            nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
            nir_builder b = nir_builder_at(nir_before_instr(instr));
            nir_def_replace(&intr->def, nir_imm_zero(&b, 1, intr->def.bit_size));
            progress = true;
         }
      }
      return nir_progress(progress, impl, nir_metadata_control_flow);
   }
   nir_variable *iv = nir_local_variable_create(impl, glsl_uint_type(), "invocacion");

   /* gl_InvocationID → la variable del bucle */
   nir_builder b = nir_builder_create(impl);
   nir_foreach_block(block, impl) {
      nir_foreach_instr_safe(instr, block) {
         if (instr->type != nir_instr_type_intrinsic)
            continue;
         nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
         if (intr->intrinsic != nir_intrinsic_load_invocation_id)
            continue;
         b.cursor = nir_before_instr(instr);
         nir_def_replace(&intr->def, nir_load_var(&b, iv));
      }
   }

   nir_cf_list body;
   nir_cf_extract(&body, nir_before_impl(impl), nir_after_impl(impl));
   b.cursor = nir_before_impl(impl);
   nir_store_var(&b, iv, nir_imm_int(&b, 0), 1);
   nir_loop *loop = nir_push_loop(&b);
   {
      nir_def *i = nir_load_var(&b, iv);
      nir_break_if(&b, nir_uge_imm(&b, i, n));
      nir_cf_reinsert(&body, b.cursor);
      b.cursor = nir_after_cf_list(&loop->body);
      nir_end_primitive(&b, .stream_id = 0);
      nir_store_var(&b, iv, nir_iadd_imm(&b, nir_load_var(&b, iv), 1), 1);
   }
   nir_pop_loop(&b, loop);
   nir_progress(true, impl, nir_metadata_none);

   if (nir->info.gs.vertices_out * n > 1024)
      mesa_logw("tesla: GS con %u invocaciones de %u vértices: pasa de los 1024 del hardware",
                n, nir->info.gs.vertices_out);
   nir->info.gs.vertices_out = MIN2(nir->info.gs.vertices_out * n, 1024);
   nir->info.gs.invocations = 1;
   BITSET_CLEAR(nir->info.system_values_read, SYSTEM_VALUE_INVOCATION_ID);
   return true;
}

static bool tvk_lower_subgroup_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data);

/* Los fetch de nir_lower_input_attachments llevan capa (is_array): se quita */
static bool
tvk_ia_sin_capa_instr(nir_builder *b, nir_instr *instr, void *data)
{
   if (instr->type != nir_instr_type_tex)
      return false;
   nir_tex_instr *tex = nir_instr_as_tex(instr);
   nir_deref_instr *d = nir_get_tex_deref(tex, nir_tex_src_texture_deref);
   if (!d || !tex->is_array)
      return false;
   nir_variable *var = nir_deref_instr_get_variable(d);
   if (!var)
      return false;
   const enum glsl_sampler_dim dim = glsl_get_sampler_dim(glsl_without_array(var->type));
   if (dim != GLSL_SAMPLER_DIM_SUBPASS && dim != GLSL_SAMPLER_DIM_SUBPASS_MS)
      return false;
   const int c = nir_tex_instr_src_index(tex, nir_tex_src_coord);
   b->cursor = nir_before_instr(instr);
   nir_src_rewrite(&tex->src[c].src, nir_trim_vector(b, tex->src[c].src.ssa, 2));
   tex->is_array = false;
   tex->coord_components = 2;
   return true;
}

static void
tvk_preprocess_nir(struct vk_physical_device *vk_pdev, nir_shader *nir,
                   const struct vk_pipeline_robustness_state *rs)
{
   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));

   if (tvk_watch) tvk_watch("nir-preprocess", nir->info.stage);
   nir_lower_compute_system_values_options csv = {
      .has_base_workgroup_id = false,
   };
   NIR_PASS(_, nir, nir_lower_compute_system_values, &csv);
   NIR_PASS(_, nir, nir_lower_system_values);
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_subgroup_instr, nir_metadata_control_flow, NULL);
   if (nir->info.stage == MESA_SHADER_GEOMETRY)
      NIR_PASS(_, nir, tvk_lower_gs_invocations);

   /* input attachments: subpassLoad → texelFetch en la posición del fragmento, con la unidad de textura de su vista
    * (se reparten como las imágenes muestreadas). Sin multiview la capa es siempre 0: el fetch va sin capa, porque
    * la vista 2D tiene una TIC TWO_D. Antes de pasar gl_FragCoord a entrada: el codegen no sabe load_frag_coord */
   if (nir->info.stage == MESA_SHADER_FRAGMENT) {
      bool ia = false;
      const nir_input_attachment_options ia_opts = { 0 };
      NIR_PASS(ia, nir, nir_lower_input_attachments, &ia_opts);
      if (ia)
      {
         NIR_PASS(_, nir, nir_shader_instructions_pass, tvk_ia_sin_capa_instr, nir_metadata_control_flow, NULL);
         NIR_PASS(_, nir, nir_opt_dce);   /* (la carga de gl_Layer que queda sin usar) */
      }
   }

   /* gl_FragCoord, gl_PointCoord, gl_PrimitiveID y gl_Layer: el compilador nv50 los quiere como entradas
    * (POSITION, PCOORD, PRIMID, LAYER); como valor del sistema lee gl_PrimitiveID donde está en el GS */
   if (nir->info.stage == MESA_SHADER_FRAGMENT) {
      const nir_lower_sysvals_to_varyings_options sv = { .frag_coord = true, .point_coord = true,
                                                         .primitive_id = true, .layer_id = true };
      NIR_PASS(_, nir, nir_lower_sysvals_to_varyings, &sv);
   }

   /* Un shader de vértices puede leer lo que ya escribió (vkcube lee gl_Position): el compilador
    * no sabe leer salidas, así que van a temporales y se escriben al final */
   if (nir->info.stage == MESA_SHADER_VERTEX || nir->info.stage == MESA_SHADER_GEOMETRY) {
      NIR_PASS(_, nir, nir_lower_io_vars_to_temporaries, nir_shader_get_entrypoint(nir),
               nir_var_shader_out);
      NIR_PASS(_, nir, nir_lower_global_vars_to_local);
      NIR_PASS(_, nir, nir_lower_var_copies);
      NIR_PASS(_, nir, nir_lower_vars_to_ssa);
   }

   /* entradas y salidas con índice dinámico (arrays recorridos en un bucle): el codegen no sabe leerlas (los
    * atributos o varyings indirectos salían mal), así que se pasan a una cadena de accesos directos */
   /* (en el fragment shader las entradas, después de emular interpolateAt*: tvk_lower_nir) */
   if (nir->info.stage != MESA_SHADER_COMPUTE)
      NIR_PASS(_, nir, nir_lower_indirect_derefs_to_if_else_trees,
               nir->info.stage == MESA_SHADER_FRAGMENT ? nir_var_shader_out : nir_var_shader_in | nir_var_shader_out,
               UINT32_MAX);
   if (tvk_watch) tvk_watch("runtime-cache", nir->info.stage);
}

/* Lo que influye en la compilación además del SPIR-V: el sombreado por muestra del fragment shader */
static float
tvk_min_sample_shading(const struct vk_graphics_pipeline_state *state)
{
   return state && state->ms && state->ms->sample_shading_enable ? MAX2(state->ms->min_sample_shading, 1e-6f)
                                                                  : 0.0f;
}

static void
tvk_hash_state(struct vk_physical_device *vk_pdev, const struct vk_graphics_pipeline_state *state,
               const struct vk_features *enabled_features, VkShaderStageFlags stages,
               blake3_hash blake3_out)
{
   struct mesa_blake3 h;
   _mesa_blake3_init(&h);
   _mesa_blake3_update(&h, &stages, sizeof(stages));
   const bool nulos = enabled_features->nullDescriptor;   /* acota siempre los SSBO y las imágenes */
   _mesa_blake3_update(&h, &nulos, sizeof(nulos));
   if (stages & VK_SHADER_STAGE_FRAGMENT_BIT) {
      const float m = tvk_min_sample_shading(state);
      _mesa_blake3_update(&h, &m, sizeof(m));
   }
   _mesa_blake3_final(&h, blake3_out);
}

/* ---- Descriptores → ranuras ---- */

struct tvk_slot_map {
   bool global_tex; /* buffers by address are read through a texture, not g[] */
   bool overflow;
   /* base de ranura por (conjunto, enlace); -1 si no es un buffer */
   int16_t base[TVK_MAX_SETS][64];
   /* unidad de textura (TIC) y de sampler (TSC) por (conjunto, enlace); -1 si no tiene */
   int16_t tex[TVK_MAX_SETS][64];
   int16_t smp[TVK_MAX_SETS][64];
   int16_t img[TVK_MAX_SETS][64];   /* almacenamiento: en cálculo índice en sh->img, en gráficos unidad TIC */
   int32_t off[TVK_MAX_SETS][64];   /* bloques inline: desplazamiento en el UBO del conjunto (-1 si no) */
   int16_t global;                  /* memoria global: ranura g[] (cálculo) o unidad de textura (gráficos); -1 */
   struct tvk_shader *sh;   /* para añadir unidades de textureGather de otro componente */
   /* los índices [64] son compactos: el k-ésimo enlace que existe en el conjunto (los números de enlace pueden ser
    * cualquiera, el CTS usa 0x7ffe y 0xfffe); bnum da su número */
   uint32_t bnum[TVK_MAX_SETS][64];
   uint8_t nb[TVK_MAX_SETS];
};

/* Índice compacto del enlace (set, binding) en el mapa, o -1 */
static int
tvk_map_idx(const struct tvk_slot_map *map, uint32_t set, uint32_t binding)
{
   if (set >= TVK_MAX_SETS)
      return -1;
   for (unsigned k = 0; k < map->nb[set]; k++)
      if (map->bnum[set][k] == binding)
         return k;
   return -1;
}

static void
tvk_build_slots(struct tvk_shader *sh, struct tvk_slot_map *map,
                uint32_t set_count, struct vk_descriptor_set_layout * const *set_layouts, bool global, bool global_tex)
{
   memset(map, 0xff, sizeof(*map));
   map->overflow = false;
   map->global_tex = global && global_tex;
   memset(map->nb, 0, sizeof(map->nb));
   memset(sh->ssbo_unit, 0xff, sizeof(sh->ssbo_unit));
   for (uint32_t s = 0; s < MIN2(set_count, TVK_MAX_SETS); s++) {
      if (!set_layouts[s])
         continue;
      struct tvk_descriptor_set_layout *l = tvk_set_layout(set_layouts[s]);
      for (uint32_t bn = 0; bn < l->binding_count && map->nb[s] < 64; bn++) {
         const struct tvk_descriptor_set_binding *bd = &l->binding[bn];
         /* los huecos entre números de enlace no existen (count 0; los bloques inline también tienen 0) */
         if (!bd->count && bd->type != VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK)
            continue;
         const uint32_t b = map->nb[s]++;
         map->bnum[s][b] = bn;
         bool dyn = bd->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC ||
                    bd->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
         bool ssbo = bd->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
                     bd->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
         bool ubo = bd->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                    bd->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
         bool has_tex = bd->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
                        bd->type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
                        bd->type == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT ||
                        bd->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
         bool has_smp = bd->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
                        bd->type == VK_DESCRIPTOR_TYPE_SAMPLER;
         if (has_tex) {
            map->tex[s][b] = sh->tex_count;
            for (uint32_t i = 0; i < bd->count && sh->tex_count < TVK_MAX_TEXTURES; i++)
               sh->tex[sh->tex_count++] = (struct tvk_slot) { .set = s, .desc_index = bd->desc_index + i };
         }
         if (has_smp) {
            map->smp[s][b] = sh->smp_count;
            for (uint32_t i = 0; i < bd->count && sh->smp_count < TVK_MAX_TEXTURES; i++)
               sh->smp[sh->smp_count++] = (struct tvk_slot) { .set = s, .desc_index = bd->desc_index + i };
         }
         if (has_tex || has_smp)
            continue;
         if (bd->type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ||
             bd->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
            const bool cs = sh->vk.stage == MESA_SHADER_COMPUTE;
            uint8_t *count = cs ? &sh->img_count : &sh->tex_count;
            struct tvk_slot *slots = cs ? sh->img : sh->tex;
            const uint32_t max = cs ? TVK_MAX_IMAGES : TVK_MAX_TEXTURES;
            map->overflow |= bd->count > max - *count;
            map->img[s][b] = *count;
            for (uint32_t i = 0; i < bd->count && *count < max; i++)
               slots[(*count)++] = (struct tvk_slot) { .set = s, .desc_index = bd->desc_index + i };
            continue;
         }
         if (bd->type == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK) {
            /* todos los bloques del conjunto comparten un UBO: la ranura se crea con el primero */
            int slot = -1;
            for (uint32_t b2 = 0; b2 < b; b2++)
               if (l->binding[map->bnum[s][b2]].type == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK &&
                   map->base[s][b2] >= 0)
                  slot = map->base[s][b2];
            if (slot < 0 && sh->ubo_count < TVK_MAX_UBOS) {
               slot = sh->ubo_count + 1;
               sh->ubo[sh->ubo_count++] = (struct tvk_slot) { .set = s, .desc_index = l->inline_desc };
            }
            map->base[s][b] = slot;
            map->off[s][b] = bd->inline_off;
            continue;
         }
         if (!ssbo && !ubo)
            continue;
         uint8_t *count = ssbo ? &sh->ssbo_count : &sh->ubo_count;
         struct tvk_slot *slots = ssbo ? sh->ssbo : sh->ubo;
         uint32_t max = ssbo ? TVK_MAX_SSBOS : TVK_MAX_UBOS;
         map->overflow |= bd->count > max - *count;
         /* los UBO empiezan en c1 (c0 son las constantes de empuje) */
         map->base[s][b] = *count + (ubo ? 1 : 0);
         for (uint32_t i = 0; i < bd->count && *count < max; i++) {
            slots[(*count)++] = (struct tvk_slot) {
               .set = s,
               .dynamic = dyn,
               .dynamic_index = dyn ? bd->dynamic_index + i : 0,
               .desc_index = bd->desc_index + i,
            };
            /* en los gráficos un SSBO se lee como textura de buffer: también una unidad de textura */
            if (ssbo && sh->vk.stage != MESA_SHADER_COMPUTE && sh->tex_count < TVK_MAX_TEXTURES) {
               struct tvk_slot t = slots[*count - 1];
               t.ssbo = 1;
               sh->ssbo_unit[*count - 1] = sh->tex_count;
               sh->tex[sh->tex_count++] = t;
            }
         }
      }
   }
   /* direcciones de buffer: una ranura más, después de las de los conjuntos (en cálculo antes de las imágenes, que
    * van tras los SSBO) */
   if (global) {
      if (!map->global_tex && sh->ssbo_count < TVK_MAX_SSBOS) {
         map->global = sh->ssbo_count;
         sh->ssbo[sh->ssbo_count++] = (struct tvk_slot) { .global = 1 };
      } else if (map->global_tex && sh->tex_count < TVK_MAX_TEXTURES) {
         map->global = sh->tex_count;
         sh->tex[sh->tex_count++] = (struct tvk_slot) { .global = 1 };
      }
   }
}

/* ¿Usa el shader direcciones de buffer (PhysicalStorageBuffer)? */
static bool
tvk_usa_global(nir_shader *nir)
{
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type == nir_instr_type_deref &&
                nir_deref_mode_may_be(nir_instr_as_deref(instr), nir_var_mem_global))
               return true;
            if (instr->type == nir_instr_type_intrinsic) {
               switch (nir_instr_as_intrinsic(instr)->intrinsic) {
               case nir_intrinsic_load_global:
               case nir_intrinsic_load_global_constant:
               case nir_intrinsic_store_global:
               case nir_intrinsic_global_atomic:
               case nir_intrinsic_global_atomic_swap:
                  return true;
               default:
                  break;
               }
            }
         }
      }
   }
   return false;
}

/* Does a compute shader only read by address? Then the reads can go through the texture, as in drawing shaders, and the
 * optimizer can stay on. Without it Apple's tent filter took 19 s to compile, ran out of registers and drew nothing
 * (2026-12-29). Anything that might write, or must see another thread's write, keeps g[]. */
static bool
tvk_global_only_read(nir_shader *nir)
{
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
            switch (in->intrinsic) {
            case nir_intrinsic_load_global:
            case nir_intrinsic_load_global_constant:
               if (nir_intrinsic_access(in) & (ACCESS_VOLATILE | ACCESS_COHERENT))
                  return false;
               break;
            case nir_intrinsic_load_deref:
               if (nir_deref_mode_may_be(nir_src_as_deref(in->src[0]), nir_var_mem_global) &&
                   (nir_intrinsic_access(in) & (ACCESS_VOLATILE | ACCESS_COHERENT)))
                  return false;
               break;
            case nir_intrinsic_store_global:
            case nir_intrinsic_global_atomic:
            case nir_intrinsic_global_atomic_swap:
               return false;
            case nir_intrinsic_store_deref:
            case nir_intrinsic_copy_deref:
            case nir_intrinsic_memcpy_deref:
            case nir_intrinsic_deref_atomic:
            case nir_intrinsic_deref_atomic_swap:
               if (nir_deref_mode_may_be(nir_src_as_deref(in->src[0]), nir_var_mem_global))
                  return false;
               break;
            default:
               break;
            }
         }
      }
   }
   return true;
}

/* Palabra de 32 bits en la dirección a (alineada a 4) con la textura RGBA32UI de la memoria global */
static nir_def *
tvk_global_block(nir_builder *b, unsigned unit, nir_def *a)
{
   nir_tex_instr *tex = nir_tex_instr_create(b->shader, 1);
   tex->op = nir_texop_txf;
   tex->sampler_dim = GLSL_SAMPLER_DIM_BUF;
   tex->dest_type = nir_type_uint32;
   tex->coord_components = 1;
   tex->texture_index = unit;
   tex->sampler_index = 0;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_ushr_imm(b, a, 4));
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(b, &tex->instr);
   return &tex->def;
}

static nir_def *
tvk_global_palabra(nir_builder *b, unsigned unit, nir_def *a)
{
   return nir_vector_extract(b, tvk_global_block(b, unit, a), nir_iand_imm(b, nir_ushr_imm(b, a, 2), 3));
}

/* For the size report: reads of buffer memory by size, known alignment and loop. */
static __thread struct { unsigned n, words, aligned, looped; } tvk_loads;
static void
tvk_count_load(const nir_intrinsic_instr *intr, unsigned bytes, unsigned mul)
{
   bool loop = false;
   for (const nir_cf_node *n = &intr->instr.block->cf_node; n; n = n->parent)
      loop |= n->type == nir_cf_node_loop;
   tvk_loads.n++;
   tvk_loads.words += DIV_ROUND_UP(bytes, 4);
   tvk_loads.aligned += mul >= 16;
   tvk_loads.looped += loop;
}

/* The fetch path uses just the low address word. Follow only operations
 * that preserve that word, plus literal byte offsets. Never guess an index. */
static nir_intrinsic_instr *
tvk_address_word(nir_def *addr, uint32_t *delta, uint32_t *component)
{
   nir_scalar s = nir_scalar_chase_movs(nir_get_scalar(addr, 0));
   *delta = 0;
   while (nir_scalar_is_alu(s)) {
      nir_op op = nir_scalar_as_alu(s)->op;
      if (op == nir_op_iadd) {
         nir_scalar x = nir_scalar_chase_alu_src(s, 0);
         nir_scalar y = nir_scalar_chase_alu_src(s, 1);
         if (!nir_scalar_is_const(x) && !nir_scalar_is_const(y))
            return NULL;
         *delta += (uint32_t)nir_scalar_as_uint(nir_scalar_is_const(x) ? x : y);
         s = nir_scalar_is_const(x) ? y : x;
      } else if (op == nir_op_pack_64_2x32_split || op == nir_op_pack_64_2x32 ||
                 op == nir_op_u2u64 || op == nir_op_u2u32 ||
                 op == nir_op_unpack_64_2x32_split_x) {
         s = nir_scalar_chase_alu_src(s, 0);
      } else {
         return NULL;
      }
      if (s.def->bit_size < 32)
         return NULL;
   }
   *component = s.comp * (s.def->bit_size / 8);
   return nir_scalar_as_intrinsic(s);
}

static bool
tvk_global_read(nir_intrinsic_instr *in)
{
   return in && (in->intrinsic == nir_intrinsic_load_global ||
                 in->intrinsic == nir_intrinsic_load_global_constant) &&
          !(nir_intrinsic_access(in) & ACCESS_VOLATILE);
}

struct tvk_promotion {
   struct tvk_shader *shader;
   bool table, literal;
};

static bool
tvk_promote_constant(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
   struct tvk_promotion *pass = data;
   struct tvk_shader *sh = pass->shader;
   if (!tvk_global_read(in) || in->def.bit_size != 32 || in->def.num_components > 4)
      return false;

   unsigned n = in->def.num_components;
   uint32_t offset, component;
   nir_intrinsic_instr *root = tvk_address_word(in->src[0].ssa, &offset, &component);
   struct tvk_constant key = { .field = TVK_DIRECT_PUSH };
   if (pass->table != tvk_global_read(root))
      return false;
   if (pass->table) {
      if (root->def.bit_size < 32)
         return false;
      uint32_t field;
      root = tvk_address_word(root->src[0].ssa, &field, &key.push);
      key.field = field + component;
      if (key.field >= 65536)
         return false;
   } else {
      key.push = component;
   }
   if (!root || root->def.bit_size < 32 || root->intrinsic != nir_intrinsic_load_push_constant ||
       !nir_src_is_const(root->src[0]))
      return false;
   key.push += nir_intrinsic_base(root) + nir_src_as_uint(root->src[0]);
   /* The translator adds the guest bias to Metal addresses. Stage constants
    * and argument tables are already physical. Check the kind at draw time. */
   key.bias = offset & 0x80000000u;
   offset -= key.bias;
   if (key.push > TVK_MAX_PUSH - 8 || (offset & 3) || offset > 65536 - 4*n)
      return false;
   key.end = offset + 4*n;
   unsigned j = 0;
   while (j < sh->constant_count) {
      struct tvk_constant *old = &sh->constants[j];
      if (old->push == key.push && old->field == key.field && old->bias == key.bias) {
         old->end = MAX2(old->end, key.end);
         break;
      }
      j++;
   }
   if (j == sh->constant_count) {
      if (sh->ubo_count + j >= TVK_MAX_UBOS)
         return false;
      sh->constants[sh->constant_count++] = key;
   }

   b->cursor = nir_before_instr(&in->instr);
   /* A draw can bind all its constants on 256-byte boundaries. In that
    * variant every byte offset is literal, with no dependent c0 read. */
   if (pass->literal) {
      nir_def *v = nir_load_ubo(b, n, 32, nir_imm_int(b, 1 + sh->ubo_count + j),
         nir_imm_int(b, offset), .align_mul = 4, .range_base = offset, .range = 4*n);
      nir_def_rewrite_uses(&in->def, v);
      nir_instr_remove(&in->instr);
      return true;
   }
   /* Private tail of c0. The driver writes the low eight address bits. */
   nir_def *low = nir_load_ubo(b, 1, 32, nir_imm_int(b, 0),
      nir_imm_int(b, TVK_MAX_PUSH + 4*j), .align_mul = 4,
      .range_base = TVK_MAX_PUSH + 4*j, .range = 4);
   nir_def *v = nir_load_ubo(b, n, 32, nir_imm_int(b, 1 + sh->ubo_count + j),
      nir_iadd_imm(b, low, offset), .align_mul = 4,
      .range_base = offset, .range = MIN2(65536 - offset, 252 + 4*n));
   nir_def_rewrite_uses(&in->def, v);
   nir_instr_remove(&in->instr);
   return true;
}

/* Memoria global (bufferDeviceAddress). En cálculo, accesos a la ranura g[] que cubre los 4 GiB bajos con los 32
 * bits bajos de la dirección; en gráficos (sin memoria global ni escrituras) lecturas de la textura de [0, 2 GiB). */
static bool
tvk_lower_global_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   const struct tvk_slot_map *map = data;
   const bool cs = !map->global_tex; /* g[] */
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *r = NULL;
   switch (intr->intrinsic) {
   case nir_intrinsic_load_global:
   case nir_intrinsic_load_global_constant: {
      nir_def *a = nir_unpack_64_2x32_split_x(b, intr->src[0].ssa);
      const unsigned nc = intr->def.num_components, bs = intr->def.bit_size;
      if (cs) {
         r = nir_load_ssbo(b, nc, bs, nir_imm_int(b, map->global), a,
                           .access = nir_intrinsic_access(intr), .align_mul = nir_intrinsic_align_mul(intr),
                           .align_offset = nir_intrinsic_align_offset(intr));
         break;
      }
      nir_def *comp[NIR_MAX_VEC_COMPONENTS];
      const unsigned mul = nir_intrinsic_align_mul(intr), low = nir_intrinsic_align_offset(intr) & 15;
      tvk_count_load(intr, nc * bs / 8, mul);
      /* One fetch brings 16 bytes. Where the address says which block a word is in, fetch each block once
       * instead of once per word: WindowServer's full-screen colour shader spent 250 ms a frame on
       * fetches of its constants (2026-12-29). Rounding down here also lets CSE join separate loads. */
      if (bs == 32 && mul >= 16 && !(low & 3)) {
         nir_def *start = nir_iadd_imm(b, a, -(int64_t)low), *block = NULL;
         for (unsigned c = 0; c < nc; c++) {
            const unsigned at = low + c * 4;
            if (!block || !(at & 15))
               block = tvk_global_block(b, map->global, nir_iadd_imm(b, start, at & ~15u));
            comp[c] = nir_channel(b, block, (at >> 2) & 3);
         }
         r = nir_vec(b, comp, nc);
         break;
      }
      for (unsigned c = 0; c < nc; c++) {
         nir_def *ac = nir_iadd_imm(b, a, c * bs / 8);
         if (bs == 64) {
            comp[c] = nir_pack_64_2x32_split(b, tvk_global_palabra(b, map->global, ac),
                                             tvk_global_palabra(b, map->global, nir_iadd_imm(b, ac, 4)));
         } else if (bs == 32) {
            comp[c] = tvk_global_palabra(b, map->global, ac);
         } else {
            nir_def *w = tvk_global_palabra(b, map->global, nir_iand_imm(b, ac, ~3u));
            nir_def *v = nir_ubitfield_extract(b, w, nir_imul_imm(b, nir_iand_imm(b, ac, 3), 8),
                                               nir_imm_int(b, bs));
            comp[c] = nir_u2uN(b, v, bs);
         }
      }
      r = nir_vec(b, comp, nc);
      break;
   }
   case nir_intrinsic_store_global: {
      if (!cs) {
         mesa_logw_once("tesla: escritura en memoria global desde un shader gráfico (no se puede)");
         break;
      }
      nir_def *a = nir_unpack_64_2x32_split_x(b, intr->src[1].ssa);
      nir_store_ssbo(b, intr->src[0].ssa, nir_imm_int(b, map->global), a,
                     .write_mask = nir_intrinsic_write_mask(intr), .access = nir_intrinsic_access(intr),
                     .align_mul = nir_intrinsic_align_mul(intr), .align_offset = nir_intrinsic_align_offset(intr));
      break;
   }
   case nir_intrinsic_global_atomic:
   case nir_intrinsic_global_atomic_swap: {
      const bool swap = intr->intrinsic == nir_intrinsic_global_atomic_swap;
      if (!cs) {
         mesa_logw_once("tesla: atómico en memoria global desde un shader gráfico (no se puede)");
         r = nir_imm_zero(b, 1, intr->def.bit_size);
         break;
      }
      nir_def *a = nir_unpack_64_2x32_split_x(b, intr->src[0].ssa);
      if (swap)
         r = nir_ssbo_atomic_swap(b, intr->def.bit_size, nir_imm_int(b, map->global), a, intr->src[1].ssa,
                                  intr->src[2].ssa, .atomic_op = nir_intrinsic_atomic_op(intr));
      else
         r = nir_ssbo_atomic(b, intr->def.bit_size, nir_imm_int(b, map->global), a, intr->src[1].ssa,
                             .atomic_op = nir_intrinsic_atomic_op(intr));
      break;
   }
   default:
      return false;
   }
   if (r)
      nir_def_rewrite_uses(&intr->def, r);
   nir_instr_remove(&intr->instr);
   return true;
}

static bool
tvk_lower_descriptors_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   const struct tvk_slot_map *map = data;

   switch (intr->intrinsic) {
   case nir_intrinsic_vulkan_resource_index: {
      uint32_t set = nir_intrinsic_desc_set(intr);
      uint32_t binding = nir_intrinsic_binding(intr);
      const int k = tvk_map_idx(map, set, binding);
      int base = k >= 0 ? map->base[set][k] : -1;
      int off = k >= 0 ? map->off[set][k] : -1;
      b->cursor = nir_before_instr(&intr->instr);
      nir_def *idx = nir_iadd_imm(b, intr->src[0].ssa, base < 0 ? 0 : base);
      nir_def *res = nir_vec2(b, idx, nir_imm_int(b, off < 0 ? 0 : off));
      nir_def_rewrite_uses(&intr->def, res);
      nir_instr_remove(&intr->instr);
      return true;
   }
   case nir_intrinsic_vulkan_resource_reindex: {
      b->cursor = nir_before_instr(&intr->instr);
      nir_def *idx = nir_iadd(b, nir_channel(b, intr->src[0].ssa, 0), intr->src[1].ssa);
      nir_def *res = nir_vec2(b, idx, nir_channel(b, intr->src[0].ssa, 1));
      nir_def_rewrite_uses(&intr->def, res);
      nir_instr_remove(&intr->instr);
      return true;
   }
   case nir_intrinsic_load_vulkan_descriptor:
      nir_def_rewrite_uses(&intr->def, intr->src[0].ssa);
      nir_instr_remove(&intr->instr);
      return true;
   default:
      return false;
   }
}

/* Índices dinámicos en arrays de descriptores (shader*ArrayDynamicIndexing): el hardware lleva la unidad de
 * textura, la ranura c[] y la g[] en la instrucción, así que se elige al ejecutar con una cadena de if (un
 * índice fuera del array da el último elemento: el resultado no está definido en Vulkan). emite(b, i, data)
 * genera el acceso al elemento i y devuelve su resultado (NULL si no tiene). */
typedef nir_def *(*tvk_emite_fn)(nir_builder *b, unsigned i, void *data);

static nir_def *
tvk_cadena(nir_builder *b, nir_def *idx, unsigned i, unsigned n, tvk_emite_fn emite, void *data)
{
   if (i + 1 >= n)
      return emite(b, i, data);
   /* A tree over [i, n), not a ladder: a pixel passes log2(n) branches instead of up to n-1 (2026-12-30, WindowServer's
    * blur picks its texture at run time). Unsigned compare, so an index out of range still takes the last one. */
   const unsigned mid = i + (n - i) / 2;
   nir_push_if(b, nir_ult_imm(b, idx, mid));
   nir_def *a = tvk_cadena(b, idx, i, mid, emite, data);
   nir_push_else(b, NULL);
   nir_def *e = tvk_cadena(b, idx, mid, n, emite, data);
   nir_pop_if(b, NULL);
   return a ? nir_if_phi(b, a, e) : NULL;
}

/* La misma cadena, pero emitiendo varios accesos a la vez (agrupación): en cada hoja se generan
 * todos los accesos del grupo y se devuelve un phi por acceso (NULL en los que no tienen
 * resultado). Con un solo acceso equivale a tvk_cadena. */
typedef void (*tvk_emite_multi_fn)(nir_builder *b, unsigned i, void *data, nir_def **outs);

#define TVK_GRP_MAX 32

static void
tvk_cadena_multi(nir_builder *b, nir_def *idx, unsigned i, unsigned n,
                 tvk_emite_multi_fn emite, void *data, unsigned nouts, nir_def **outs)
{
   if (i + 1 >= n) {
      emite(b, i, data, outs);
      return;
   }
   nir_def *a[TVK_GRP_MAX], *e[TVK_GRP_MAX];
   const unsigned mid = i + (n - i) / 2; /* as in tvk_cadena */
   nir_push_if(b, nir_ult_imm(b, idx, mid));
   tvk_cadena_multi(b, idx, i, mid, emite, data, nouts, a);
   nir_push_else(b, NULL);
   tvk_cadena_multi(b, idx, mid, n, emite, data, nouts, e);
   nir_pop_if(b, NULL);
   for (unsigned k = 0; k < nouts; k++)
      outs[k] = a[k] ? nir_if_phi(b, a[k], e[k]) : NULL;
}

/* ¿Está el valor definido en otro bloque (domina a este: el NIR es SSA válido) o antes de la
 * instrucción `antes` en el mismo bloque? defmap lleva de cada def definida en el bloque a su
 * instrucción, y pos la posición (índice + 1) de cada instrucción del bloque. Sirve para saber
 * si un acceso puede adelantarse a la posición del primero de su grupo sin usar valores que
 * aún no existen. Las constantes (load_const) cuentan como listas: al expandir el grupo se
 * sube una copia de cada una que quede después del ancla (tvk_const_hoisted), porque una
 * constante se puede materializar en cualquier punto. */
static bool
tvk_def_lista(nir_def *d, struct hash_table *defmap, struct hash_table *pos, nir_instr *antes)
{
   struct hash_entry *he = _mesa_hash_table_search(defmap, d);
   if (!he)
      return true; /* definido en otro bloque (domina a este) o valor de la función */
   nir_instr *pi = he->data;
   if (pi->type == nir_instr_type_load_const)
      return true;
   struct hash_entry *ha = _mesa_hash_table_search(pos, antes);
   struct hash_entry *hp = _mesa_hash_table_search(pos, pi);
   return ha && hp && (uintptr_t)hp->data < (uintptr_t)ha->data;
}

/* Si d es una constante definida en el mismo bloque pero después del ancla, inserta una copia
 * justo antes del ancla (el cursor del builder ya está ahí) y devuelve su def; si no, devuelve
 * d. viejos/nuevos guardan las copias ya hechas en esta expansión para no repetirlas. */
static nir_def *
tvk_const_hoisted(nir_builder *b, struct hash_table *defmap, struct hash_table *pos,
                  nir_instr *ancla, nir_def *d,
                  nir_def **viejos, nir_def **nuevos, unsigned *nv)
{
   struct hash_entry *he = _mesa_hash_table_search(defmap, d);
   if (!he)
      return d;
   nir_instr *pi = he->data;
   if (pi->type != nir_instr_type_load_const || pi->block != ancla->block)
      return d;
   struct hash_entry *ha = _mesa_hash_table_search(pos, ancla);
   struct hash_entry *hp = _mesa_hash_table_search(pos, pi);
   if (!ha || !hp || (uintptr_t)hp->data < (uintptr_t)ha->data)
      return d;
   for (unsigned i = 0; i < *nv; i++)
      if (viejos[i] == d)
         return nuevos[i];
   nir_instr *c = nir_instr_clone(b->shader, pi);
   nir_builder_instr_insert(b, c);
   nir_def *nd = &nir_instr_as_load_const(c)->def;
   viejos[*nv] = d;
   nuevos[*nv] = nd;
   (*nv)++;
   return nd;
}

/* Un deref de imagen o sampler: unidad del elemento 0, índice dinámico (NULL si es constante) y longitud */
struct tvk_deref_unit {
   unsigned unit;
   nir_def *dyn;
   unsigned len;
};

static struct tvk_deref_unit
tvk_deref_unit(const struct tvk_slot_map *map, nir_src src, const int16_t units[TVK_MAX_SETS][64], unsigned max)
{
   nir_deref_instr *deref = nir_src_as_deref(src);
   struct tvk_deref_unit r = { 0, NULL, 1 };
   uint32_t elem = 0;
   if (deref->deref_type == nir_deref_type_array) {
      if (nir_src_is_const(deref->arr.index))
         elem = nir_src_as_uint(deref->arr.index);
      else
         r.dyn = deref->arr.index.ssa;
      deref = nir_deref_instr_parent(deref);
   }
   nir_variable *var = nir_deref_instr_get_variable(deref);
   uint32_t set = var->data.descriptor_set, binding = var->data.binding;
   const int k = tvk_map_idx(map, set, binding);
   int unit = k >= 0 ? units[set][k] : -1;
   r.unit = unit < 0 ? 0 : unit + elem;
   /* The layout holds more textures, samplers or images than this stage has units: tvk_build_slots stopped at the
    * table's end, and this one has no unit. Its number used to go on as it was, past the table, and was used as an
    * index into it later. Now it reads unit 0, like a binding that does not exist, and says so: the picture is
    * wrong either way, but nothing is read outside the table (review 2027-01-01). Not refused: a program that draws
    * with one wrong texture is worth more than one that gets no pipeline. A few lines per process are enough. */
   if (unit >= 0 && r.unit >= max) {
      static int told;
      if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 8)
         tvk_report("shader uses set %u binding %u element %u, but only %u units exist: it reads unit 0",
                    set, binding, elem, max);
      r.unit = 0;
   }
   if (r.dyn) {
      unsigned len = glsl_type_is_array(var->type) ? glsl_get_length(var->type) : 0;
      r.len = MAX2(1, MIN2(len ? len : max, max > r.unit ? max - r.unit : 1));
   }
   return r;
}

/* Texturas: la deref de la variable → unidad de textura (TIC) y de sampler (TSC), las mismas */
/* gather de verde, azul o alfa: otra unidad con la misma imagen y una TIC con ese componente en X */
static void
tvk_tex_gather_comp(struct tvk_shader *sh, nir_tex_instr *tex)
{
   if (tex->op != nir_texop_tg4 || !tex->component || tex->is_shadow)
      return;
   struct tvk_slot slot = sh->tex[tex->texture_index];
   slot.comp = tex->component;
   unsigned u;
   for (u = 0; u < sh->tex_count; u++)
      if (!sh->tex[u].global && sh->tex[u].set == slot.set && sh->tex[u].desc_index == slot.desc_index &&
          sh->tex[u].comp == slot.comp)
         break;
   if (u == sh->tex_count && sh->tex_count < TVK_MAX_TEXTURES)
      sh->tex[sh->tex_count++] = slot;
   if (u < sh->tex_count) {
      tex->texture_index = u;
      /* y su propia unidad de sampler: el borde va en la TSC y para el gather tiene que llevar ese componente en X
       * (tvk_borde_gather), distinto del de los accesos normales con el mismo sampler */
      if (tex->sampler_index < sh->smp_count) {
         struct tvk_slot s2 = sh->smp[tex->sampler_index];
         s2.comp = tex->component;
         unsigned v;
         for (v = 0; v < sh->smp_count; v++)
            if (sh->smp[v].set == s2.set && sh->smp[v].desc_index == s2.desc_index && sh->smp[v].comp == s2.comp)
               break;
         if (v == sh->smp_count && sh->smp_count < TVK_MAX_TEXTURES)
            sh->smp[sh->smp_count++] = s2;
         if (v < sh->smp_count)
            tex->sampler_index = v;
      }
      tex->component = 0;
   }
}

struct tvk_tex_dyn {
   nir_tex_instr *tex;
   struct tvk_shader *sh;
   struct tvk_deref_unit t, s;
   unsigned ti;            /* elemento de textura ya elegido (cadena de sampler anidada) */
};

static nir_def *tvk_tex_emite_s(nir_builder *b, unsigned i, void *data);

static nir_def *
tvk_tex_emite_final(nir_builder *b, struct tvk_tex_dyn *d, unsigned ti, unsigned si)
{
   nir_tex_instr *c = nir_instr_as_tex(nir_instr_clone(b->shader, &d->tex->instr));
   c->texture_index = d->t.unit + ti;
   c->sampler_index = d->s.unit + si;
   tvk_tex_gather_comp(d->sh, c);
   nir_builder_instr_insert(b, &c->instr);
   return &c->def;
}

static nir_def *
tvk_tex_emite_t(nir_builder *b, unsigned i, void *data)
{
   struct tvk_tex_dyn *d = data;
   if (d->s.dyn && d->s.dyn != d->t.dyn) {
      d->ti = i;
      return tvk_cadena(b, d->s.dyn, 0, d->s.len, tvk_tex_emite_s, d);
   }
   return tvk_tex_emite_final(b, d, i, d->s.dyn ? i : 0);
}

static nir_def *
tvk_tex_emite_s(nir_builder *b, unsigned i, void *data)
{
   struct tvk_tex_dyn *d = data;
   return tvk_tex_emite_final(b, d, d->ti, i);
}

/* textureGather con comparación: el hardware devuelve la profundidad sin comparar, así que se recoge sin comparación
 * y se compara en el shader (referencia OP texel) con la operación del sampler, que el driver deja en AUX al enlazar
 * (TVK_CB_AUX_CMP) */
static bool
tvk_lower_gather_cmp_instr(nir_builder *b, nir_instr *instr, void *data)
{
   struct tvk_shader *sh = data;
   if (instr->type != nir_instr_type_tex)
      return false;
   nir_tex_instr *tex = nir_instr_as_tex(instr);
   if (tex->op != nir_texop_tg4 || !tex->is_shadow)
      return false;
   const int ci = nir_tex_instr_src_index(tex, nir_tex_src_comparator);
   if (ci < 0 || tex->sampler_index >= TVK_MAX_TEXTURES)
      return false;
   b->cursor = nir_before_instr(&tex->instr);
   nir_def *ref = tex->src[ci].src.ssa;
   nir_tex_instr_remove_src(tex, ci);
   tex->is_shadow = false;
   const unsigned stage = b->shader->info.stage == MESA_SHADER_VERTEX ? 0 :
                          b->shader->info.stage == MESA_SHADER_GEOMETRY ? 1 :
                          b->shader->info.stage == MESA_SHADER_COMPUTE ? 3 : 2;
   nir_def *op = nir_load_ubo(b, 1, 32, nir_imm_int(b, 15),
                              nir_imm_int(b, TVK_CB_AUX_CMP(stage, tex->sampler_index)),
                              .align_mul = 4, .align_offset = 0, .range_base = 0, .range = ~0);
   sh->gather_cmp |= 1u << tex->sampler_index;
   b->cursor = nir_after_instr(&tex->instr);
   nir_def *t = &tex->def;
   nir_def *r = nir_vec4(b, ref, ref, ref, ref);
   const struct { VkCompareOp op; nir_def *v; } casos[] = {
      { VK_COMPARE_OP_NEVER, nir_imm_false(b) },
      { VK_COMPARE_OP_LESS, nir_flt(b, r, t) },
      { VK_COMPARE_OP_EQUAL, nir_feq(b, r, t) },
      { VK_COMPARE_OP_LESS_OR_EQUAL, nir_fge(b, t, r) },
      { VK_COMPARE_OP_GREATER, nir_flt(b, t, r) },
      { VK_COMPARE_OP_NOT_EQUAL, nir_fneu(b, r, t) },
      { VK_COMPARE_OP_GREATER_OR_EQUAL, nir_fge(b, r, t) },
   };
   nir_def *res = nir_ine_imm(b, nir_imm_ivec4(b, 1, 1, 1, 1), 0);   /* ALWAYS */
   for (unsigned i = 0; i < ARRAY_SIZE(casos); i++) {
      nir_def *v = casos[i].v;
      if (v->num_components == 1)
         v = nir_vec4(b, v, v, v, v);
      res = nir_bcsel(b, nir_ieq_imm(b, op, casos[i].op), v, res);
   }
   nir_def *f = nir_b2f32(b, res);
   nir_def_rewrite_uses_after(&tex->def, f);
   return true;
}

/* Mira un acceso a textura con deref sin tocar la instrucción: deja en d la unidad base y el
 * índice dinámico de textura y de sampler. Devuelve 0 si no hay fuente deref de textura, 1 si el
 * acceso es constante y 2 si es dinámico. */
static int
tvk_tex_mira(nir_tex_instr *tex, const struct tvk_slot_map *map, struct tvk_tex_dyn *d)
{
   int idx = nir_tex_instr_src_index(tex, nir_tex_src_texture_deref);
   if (idx < 0)
      return 0;
   d->tex = tex;
   d->sh = map->sh;
   d->ti = 0;
   d->t = tvk_deref_unit(map, tex->src[idx].src, map->tex, map->sh->tex_count);
   d->s = (struct tvk_deref_unit) { 0, NULL, 1 };
   idx = nir_tex_instr_src_index(tex, nir_tex_src_sampler_deref);
   if (idx >= 0)
      d->s = tvk_deref_unit(map, tex->src[idx].src, map->smp, map->sh->smp_count);
   return d->t.dyn || d->s.dyn ? 2 : 1;
}

/* Quita las fuentes deref de la instrucción y le pone las unidades base que tvk_tex_mira dejó en
 * d. Devuelve si tenía fuente deref de sampler. */
static bool
tvk_tex_commit(nir_tex_instr *tex, struct tvk_tex_dyn *d)
{
   int idx = nir_tex_instr_src_index(tex, nir_tex_src_texture_deref);
   nir_tex_instr_remove_src(tex, idx);
   idx = nir_tex_instr_src_index(tex, nir_tex_src_sampler_deref);
   if (idx >= 0)
      nir_tex_instr_remove_src(tex, idx);
   tex->texture_index = d->t.unit;
   tex->sampler_index = d->s.unit;
   return idx >= 0;
}

/* Termina un acceso constante: qué componentes se juntan (tg4) y con qué sampler se usa la unidad
 * final (coordenadas no normalizadas y color de borde según la vista: se eligen TIC y TSC al
 * enlazar). */
static void
tvk_tex_termina_const(const struct tvk_slot_map *map, struct tvk_tex_dyn *d, bool con_sampler)
{
   nir_tex_instr *tex = d->tex;
   tvk_tex_gather_comp(map->sh, tex);
   if (con_sampler && tex->texture_index < map->sh->tex_count) {
      uint8_t *par = &map->sh->tex[tex->texture_index].smp_par;
      const unsigned su = tex->sampler_index;
      *par = !*par || *par == su + 1 ? su + 1 : 0xff;
   }
}

static bool
tvk_lower_tex_instr(nir_builder *b, nir_instr *instr, void *data)
{
   const struct tvk_slot_map *map = data;
   if (instr->type != nir_instr_type_tex)
      return false;
   struct tvk_tex_dyn d;
   int r = tvk_tex_mira(nir_instr_as_tex(instr), map, &d);
   if (!r)
      return false;
   bool con_sampler = tvk_tex_commit(nir_instr_as_tex(instr), &d);
   if (r == 1) {
      tvk_tex_termina_const(map, &d, con_sampler);
      return true;
   }
   b->cursor = nir_before_instr(instr);
   nir_def *res = d.t.dyn ? tvk_cadena(b, d.t.dyn, 0, d.t.len, tvk_tex_emite_t, &d)
                          : tvk_cadena(b, d.s.dyn, 0, d.s.len, tvk_tex_emite_s, &d);
   nir_def_rewrite_uses(&d.tex->def, res);
   nir_instr_remove(instr);
   return true;
}

/* ---- Un solo árbol de selección por índice dinámico (accesos a textura agrupados) ----
 * Antes cada acceso con índice dinámico construía su propia cadena de if: un filtro que lee la
 * misma textura muchas veces con el mismo índice (el patrón de los filtros de convolución: misma
 * fuente, muchos desplazamientos) pagaba el árbol entero por lectura — con T texturas y S
 * samplers independientes, T*S copias por acceso. Ahora los accesos de un mismo bloque que
 * comparten índice (misma clave: valor SSA del índice, unidad y longitud de textura y de
 * sampler) se emiten en las hojas de un único árbol: un phi por acceso en cada unión.
 * Un acceso solo entra en un grupo si todas sus fuentes (fuera de los deref, que se quitan) ya
 * están definidas en la posición del primero del grupo; si no, forma su propio grupo ahí mismo.
 * Las lecturas de textura son puras: adelantarlas dentro del bloque no cambia lo que leen.
 * TVK_GROUP=0 lo apaga (cada acceso, su cadena, como antes). Si un bloque desborda las tablas,
 * todo el shader vuelve al camino por instrucción. */

struct tvk_tex_grupo {
   struct tvk_tex_dyn m[TVK_GRP_MAX];
   unsigned n;
   unsigned ti;
   struct tvk_shader *sh;
};

static void
tvk_tex_grupo_final(nir_builder *b, struct tvk_tex_grupo *g, unsigned ti, unsigned si, nir_def **outs)
{
   for (unsigned k = 0; k < g->n; k++) {
      nir_tex_instr *c = nir_instr_as_tex(nir_instr_clone(b->shader, &g->m[k].tex->instr));
      c->texture_index = g->m[0].t.unit + ti;
      c->sampler_index = g->m[0].s.unit + si;
      tvk_tex_gather_comp(g->sh, c);
      nir_builder_instr_insert(b, &c->instr);
      outs[k] = &c->def;
   }
}

static void
tvk_tex_grupo_s(nir_builder *b, unsigned i, void *data, nir_def **outs)
{
   struct tvk_tex_grupo *g = data;
   tvk_tex_grupo_final(b, g, g->ti, i, outs);
}

static void
tvk_tex_grupo_t(nir_builder *b, unsigned i, void *data, nir_def **outs)
{
   struct tvk_tex_grupo *g = data;
   if (g->m[0].s.dyn && g->m[0].s.dyn != g->m[0].t.dyn) {
      g->ti = i;
      tvk_cadena_multi(b, g->m[0].s.dyn, 0, g->m[0].s.len, tvk_tex_grupo_s, g, g->n, outs);
   } else {
      tvk_tex_grupo_final(b, g, i, g->m[0].s.dyn ? i : 0, outs);
   }
}

static bool
tvk_tex_misma_clave(const struct tvk_tex_dyn *a, const struct tvk_tex_dyn *b)
{
   return a->t.dyn == b->t.dyn && a->t.unit == b->t.unit && a->t.len == b->t.len &&
          a->s.dyn == b->s.dyn && a->s.unit == b->s.unit && a->s.len == b->s.len;
}

static bool
tvk_tex_lista(nir_tex_instr *tex, struct hash_table *defmap, struct hash_table *pos, nir_instr *ancla)
{
   for (unsigned s = 0; s < tex->num_srcs; s++) {
      if (tex->src[s].src_type == nir_tex_src_texture_deref ||
          tex->src[s].src_type == nir_tex_src_sampler_deref)
         continue;
      if (!tvk_def_lista(tex->src[s].src.ssa, defmap, pos, ancla))
         return false;
   }
   return true;
}

/* Sube al ancla las constantes que los miembros del grupo usan y están definidas después. */
static void
tvk_tex_hoist(nir_builder *b, struct hash_table *defmap, struct hash_table *pos, struct tvk_tex_grupo *g)
{
   nir_def *viejos[TVK_GRP_MAX * 8], *nuevos[TVK_GRP_MAX * 8];
   unsigned nv = 0;
   b->cursor = nir_before_instr(&g->m[0].tex->instr);
   for (unsigned k = 0; k < g->n; k++) {
      nir_tex_instr *tex = g->m[k].tex;
      for (unsigned s = 0; s < tex->num_srcs; s++) {
         nir_def *nd = tvk_const_hoisted(b, defmap, pos, &g->m[0].tex->instr,
                                         tex->src[s].src.ssa, viejos, nuevos, &nv);
         if (nd != tex->src[s].src.ssa)
            nir_src_rewrite(&tex->src[s].src, nd);
      }
   }
}

#define TVK_TEX_GRUPOS 256
#define TVK_TEX_SUELTOS 8192

/* Recorre un bloque sin tocar nada (solo tvk_tex_mira), agrupa los accesos dinámicos y después
 * aplica: constantes, grupos en orden de creación y sueltos en su posición. Devuelve -1 si el
 * bloque desborda las tablas (el llamador rehace todo el shader por el camino de siempre). */
static int
tvk_lower_tex_bloque(nir_builder *b, nir_shader *nir, nir_block *block,
                     const struct tvk_slot_map *map, bool agrupar)
{
   struct hash_table *pos = _mesa_pointer_hash_table_create(NULL);
   struct hash_table *defmap = _mesa_pointer_hash_table_create(NULL);
   uintptr_t np = 0;
   nir_foreach_instr(instr, block) {
      _mesa_hash_table_insert(pos, instr, (void *)(++np));
      nir_def *df = nir_instr_def(instr);
      if (df)
         _mesa_hash_table_insert(defmap, df, instr);
   }
   struct tvk_tex_grupo *grupos = ralloc_array(nir, struct tvk_tex_grupo, TVK_TEX_GRUPOS);
   struct tvk_tex_dyn *sueltos = ralloc_array(nir, struct tvk_tex_dyn, TVK_TEX_SUELTOS);
   struct tvk_tex_dyn *consts = ralloc_array(nir, struct tvk_tex_dyn, TVK_TEX_SUELTOS);
   unsigned ng = 0, ns = 0, nc = 0;
   bool progreso = false, desborda = false;
   nir_foreach_instr(instr, block) {
      if (instr->type != nir_instr_type_tex)
         continue;
      struct tvk_tex_dyn d;
      int r = tvk_tex_mira(nir_instr_as_tex(instr), map, &d);
      if (!r)
         continue;
      progreso = true;
      if (r == 1) {
         if (nc == TVK_TEX_SUELTOS) {
            desborda = true;
            break;
         }
         consts[nc++] = d;
         continue;
      }
      struct tvk_tex_grupo *g = NULL;
      if (agrupar) {
         for (unsigned i = 0; i < ng; i++) {
            if (grupos[i].n < TVK_GRP_MAX &&
                tvk_tex_misma_clave(&grupos[i].m[0], &d) &&
                tvk_tex_lista(d.tex, defmap, pos, &grupos[i].m[0].tex->instr)) {
               g = &grupos[i];
               break;
            }
         }
      }
      if (g) {
         g->m[g->n++] = d;
      } else if (ng < TVK_TEX_GRUPOS) {
         g = &grupos[ng++];
         memset(g, 0, sizeof(*g));
         g->sh = map->sh;
         g->m[g->n++] = d;
      } else if (ns < TVK_TEX_SUELTOS) {
         sueltos[ns++] = d;
      } else {
         desborda = true;
         break;
      }
   }
   if (!desborda) {
      for (unsigned i = 0; i < nc; i++) {
         bool con_sampler = tvk_tex_commit(consts[i].tex, &consts[i]);
         tvk_tex_termina_const(map, &consts[i], con_sampler);
      }
      for (unsigned i = 0; i < ng; i++) {
         struct tvk_tex_grupo *g = &grupos[i];
         nir_def *res[TVK_GRP_MAX];
         for (unsigned k = 0; k < g->n; k++)
            tvk_tex_commit(g->m[k].tex, &g->m[k]);
         tvk_tex_hoist(b, defmap, pos, g);
         b->cursor = nir_before_instr(&g->m[0].tex->instr);
         if (g->m[0].t.dyn)
            tvk_cadena_multi(b, g->m[0].t.dyn, 0, g->m[0].t.len, tvk_tex_grupo_t, g, g->n, res);
         else
            tvk_cadena_multi(b, g->m[0].s.dyn, 0, g->m[0].s.len, tvk_tex_grupo_s, g, g->n, res);
         for (unsigned k = 0; k < g->n; k++) {
            nir_def_rewrite_uses(&g->m[k].tex->def, res[k]);
            nir_instr_remove(&g->m[k].tex->instr);
         }
      }
      for (unsigned i = 0; i < ns; i++) {
         struct tvk_tex_dyn *d = &sueltos[i];
         tvk_tex_commit(d->tex, d);
         b->cursor = nir_before_instr(&d->tex->instr);
         nir_def *res = d->t.dyn ? tvk_cadena(b, d->t.dyn, 0, d->t.len, tvk_tex_emite_t, d)
                                 : tvk_cadena(b, d->s.dyn, 0, d->s.len, tvk_tex_emite_s, d);
         nir_def_rewrite_uses(&d->tex->def, res);
         nir_instr_remove(&d->tex->instr);
      }
   }
   _mesa_hash_table_destroy(pos, NULL);
   _mesa_hash_table_destroy(defmap, NULL);
   return desborda ? -1 : (int)progreso;
}

static bool
tvk_lower_tex_agrupado(nir_shader *nir, const struct tvk_slot_map *map)
{
   const char *e = getenv("TVK_GROUP");
   const bool agrupar = !e || strcmp(e, "0");
   bool progreso = false;
   nir_foreach_function_impl(impl, nir) {
      nir_builder b = nir_builder_create(impl);
      bool p = false;
      nir_foreach_block(block, impl) {
         int r = tvk_lower_tex_bloque(&b, nir, block, map, agrupar);
         if (r < 0)
            return nir_shader_instructions_pass(nir, tvk_lower_tex_instr,
                                                nir_metadata_control_flow, (void *)map);
         p |= r;
      }
      progreso |= nir_progress(p, impl, nir_metadata_control_flow);
   }
   return progreso;
}

/* imageLoad/imageStore sin formato en el shader (shaderStorage{Read,Write}WithoutFormat): el codegen necesita
 * el formato al compilar, así que se elige al ejecutar entre los formatos de almacenamiento del mismo tipo
 * (float, int o uint) con el enum pipe_format de la vista que el driver deja en el bloque de la superficie */
static nir_def *
tvk_image_sin_formato(nir_builder *b, nir_intrinsic_instr *intr, nir_def *fmt,
                      const enum pipe_format *f, unsigned n)
{
   const bool dest = nir_intrinsic_infos[intr->intrinsic].has_dest;
   if (!n)
      return dest ? nir_imm_zero(b, intr->def.num_components, intr->def.bit_size) : NULL;
   nir_push_if(b, nir_ieq_imm(b, fmt, f[0]));
   nir_intrinsic_instr *c = nir_instr_as_intrinsic(nir_instr_clone(b->shader, &intr->instr));
   nir_intrinsic_set_format(c, f[0]);
   nir_builder_instr_insert(b, &c->instr);
   nir_push_else(b, NULL);
   nir_def *e = tvk_image_sin_formato(b, intr, fmt, f + 1, n - 1);
   nir_pop_if(b, NULL);
   return dest ? nir_if_phi(b, &c->def, e) : NULL;
}

static nir_def *
tvk_lower_image_sin_formato(nir_builder *b, nir_intrinsic_instr *intr, unsigned g)
{
   if ((intr->intrinsic != nir_intrinsic_image_load && intr->intrinsic != nir_intrinsic_image_store) ||
       nir_intrinsic_format(intr) != PIPE_FORMAT_NONE)
      return nir_intrinsic_infos[intr->intrinsic].has_dest ? &intr->def : NULL;
   const nir_alu_type t = nir_alu_type_get_base_type(intr->intrinsic == nir_intrinsic_image_load
                                                        ? nir_intrinsic_dest_type(intr)
                                                        : nir_intrinsic_src_type(intr));
   enum pipe_format todos[64], f[64];
   const unsigned total = tvk_storage_pipe_formats(todos, ARRAY_SIZE(todos));
   unsigned n = 0;
   for (unsigned i = 0; i < total; i++) {
      const bool u = util_format_is_pure_uint(todos[i]), si = util_format_is_pure_sint(todos[i]);
      if (t == nir_type_uint ? u : t == nir_type_int ? si : !u && !si)
         f[n++] = todos[i];
   }
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *fmt = nir_load_ubo(b, 1, 32, nir_imm_int(b, 15),
                               nir_imm_int(b, TVK_CB_AUX_BUF_INFO(g) + TVK_SU_INFO_FORMAT),
                               .align_mul = 4, .align_offset = 0, .range_base = 0, .range = ~0);
   nir_def *r = tvk_image_sin_formato(b, intr, fmt, f, n);
   if (r)
      nir_def_rewrite_uses(&intr->def, r);
   nir_instr_remove(&intr->instr);
   return r;
}

/* Imágenes de almacenamiento. En cálculo, image_deref_* → image_* con el índice de la imagen (el codegen
 * le suma num_ssbos para la ranura g[]). En gráficos no hay memoria global: imageLoad → texelFetch e
 * imageSize → textureSize con la TIC de la vista; las escrituras y atómicos no se pueden (las features
 * fragmentStoresAndAtomics y vertexPipelineStoresAndAtomics están apagadas). */
/* imageLoad e imageSize de la unidad de textura unit en un shader gráfico */
static nir_def *
tvk_image_gfx(nir_builder *b, nir_intrinsic_instr *intr, unsigned unit)
{
   enum glsl_sampler_dim dim = nir_intrinsic_image_dim(intr);
   const bool cube = dim == GLSL_SAMPLER_DIM_CUBE;
   bool array = nir_intrinsic_image_array(intr);
   if (cube) {
      dim = GLSL_SAMPLER_DIM_2D;
      array = true;
   }
   const bool buf = dim == GLSL_SAMPLER_DIM_BUF;
   nir_def *res;

   switch (intr->intrinsic) {
   case nir_intrinsic_image_deref_load:
   case nir_intrinsic_image_deref_size: {
      const bool load = intr->intrinsic == nir_intrinsic_image_deref_load;
      const unsigned n = glsl_get_sampler_dim_coordinate_components(dim) + array;
      nir_tex_instr *tex = nir_tex_instr_create(b->shader, (load ? 1 : 0) + (buf ? 0 : 1));
      tex->op = load ? nir_texop_txf : nir_texop_txs;
      tex->sampler_dim = dim;
      tex->is_array = array;
      tex->dest_type = load ? nir_intrinsic_dest_type(intr) : nir_type_int32;
      tex->coord_components = load ? n : 0;
      tex->texture_index = unit;
      tex->sampler_index = 0;
      unsigned s = 0;
      if (load)
         tex->src[s++] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_trim_vector(b, intr->src[1].ssa, n));
      if (!buf)
         tex->src[s++] = nir_tex_src_for_ssa(nir_tex_src_lod, load ? intr->src[3].ssa : intr->src[1].ssa);
      nir_def_init(&tex->instr, &tex->def, load ? 4 : n, 32);
      nir_builder_instr_insert(b, &tex->instr);
      res = &tex->def;
      if (!load && cube && nir_intrinsic_image_array(intr))
         res = nir_vec3(b, nir_channel(b, res, 0), nir_channel(b, res, 1),
                        nir_udiv_imm(b, nir_channel(b, res, 2), 6));
      res = nir_pad_vector_imm_int(b, res, 0, MAX2(res->num_components, intr->def.num_components));
      res = nir_trim_vector(b, res, intr->def.num_components);
      break;
   }
   case nir_intrinsic_image_deref_samples:
      res = nir_imm_int(b, 1);
      break;
   default:
      mesa_logw_once("tesla: escritura o atómico de imagen en un shader gráfico (no se puede)");
      res = nir_intrinsic_infos[intr->intrinsic].has_dest ?
            nir_imm_zero(b, intr->def.num_components, intr->def.bit_size) : NULL;
      break;
   }
   return res;
}


struct tvk_img_dyn {
   nir_intrinsic_instr *intr;
   struct tvk_shader *sh;
   struct tvk_deref_unit u;
};

/* El acceso al elemento i del array (unit + i): en cálculo, una copia con el índice de la imagen */
static nir_def *
tvk_image_emite(nir_builder *b, unsigned i, void *data)
{
   struct tvk_img_dyn *d = data;
   const unsigned unit = d->u.unit + i;
   if (b->shader->info.stage != MESA_SHADER_COMPUTE)
      return tvk_image_gfx(b, d->intr, unit);
   if (d->sh->ssbo_count + unit >= TVK_MAX_SSBOS)
      mesa_logw("tesla: demasiados SSBO e imágenes de almacenamiento (%u + %u)", d->sh->ssbo_count, unit + 1);
   nir_def *idx = nir_imm_int(b, unit);   /* antes de la copia, que lo usa */
   nir_intrinsic_instr *c = nir_instr_as_intrinsic(nir_instr_clone(b->shader, &d->intr->instr));
   nir_builder_instr_insert(b, &c->instr);
   nir_rewrite_image_intrinsic(c, idx, false);
   return tvk_lower_image_sin_formato(b, c, d->sh->ssbo_count + unit);
}

static bool
tvk_lower_image_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   const struct tvk_slot_map *map = data;
   switch (intr->intrinsic) {
   case nir_intrinsic_image_deref_load:
   case nir_intrinsic_image_deref_store:
   case nir_intrinsic_image_deref_atomic:
   case nir_intrinsic_image_deref_atomic_swap:
   case nir_intrinsic_image_deref_size:
   case nir_intrinsic_image_deref_samples:
      break;
   default:
      return false;
   }
   const bool cs = b->shader->info.stage == MESA_SHADER_COMPUTE;
   struct tvk_img_dyn d = { intr, map->sh };
   d.u = tvk_deref_unit(map, intr->src[0], map->img, cs ? map->sh->img_count : map->sh->tex_count);
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *r = d.u.dyn ? tvk_cadena(b, d.u.dyn, 0, d.u.len, tvk_image_emite, &d) : tvk_image_emite(b, 0, &d);
   if (r)
      nir_def_rewrite_uses(&intr->def, r);
   nir_instr_remove(&intr->instr);
   return true;
}
/* image_atomic_swap: from_nir solo añade src[4] según src_components[4], que es 0 (tamaño variable), así que el dato
 * nuevo no llega y handleSUREDP lee fuera de las fuentes (aserción). src[3] sí se añade con num_components
 * componentes: con num_components = 2 y src[3] = (comparación, dato) las fuentes quedan como las espera. Es lo último
 * antes del codegen (el NIR sigue siendo válido: src[4] y el resultado también pasan a 2 componentes). */
static bool
tvk_lower_final_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   /* image_load: handleSULDP usa siempre 4 resultados (NIR los recorta si sobran) */
   if (intr->intrinsic == nir_intrinsic_image_load && intr->num_components < 4) {
      const unsigned n = intr->num_components;
      intr->num_components = 4;
      intr->def.num_components = 4;
      b->cursor = nir_after_instr(&intr->instr);
      nir_def_rewrite_uses_after(&intr->def, nir_trim_vector(b, &intr->def, n));
      return true;
   }
   /* atómico de memoria compartida sin usar el resultado: la DCE del codegen deja el ld.lock con flagsDef apuntando a
    * un resultado que ya no existe (aserción en emitFlagsWr). Un uso: se guarda en s[0x1c] (libre, antes de
    * TVK_SHARED_BASE) */
   if ((intr->intrinsic == nir_intrinsic_shared_atomic || intr->intrinsic == nir_intrinsic_shared_atomic_swap) &&
       nir_def_is_unused(&intr->def) && intr->def.bit_size == 32) {
      b->cursor = nir_after_instr(&intr->instr);
      nir_store_shared(b, &intr->def, nir_imm_int(b, 0x1c), .base = 0, .align_mul = 4, .write_mask = 1);
      return true;
   }
   /* load_shared: LoadPropagation del codegen mete la lectura de s[] como operando del uso, esté donde esté, aunque
    * haya escrituras o barreras entre medias (write_after_read). Un AND con un 0xffffffff que no conoce (AUX) la usa
    * en su sitio y los usos de después leen el registro */
   if (intr->intrinsic == nir_intrinsic_load_shared && intr->def.bit_size == 32 &&
       !nir_def_is_unused(&intr->def)) {
      b->cursor = nir_after_instr(&intr->instr);
      nir_def *unos = nir_load_ubo(b, 1, 32, nir_imm_int(b, 15), nir_imm_int(b, TVK_CB_AUX_UNOS_OFFSET),
                                   .align_mul = 4, .align_offset = 0, .range_base = 0, .range = ~0);
      nir_def *v = nir_iand(b, &intr->def, unos);
      nir_def_rewrite_uses_after(&intr->def, v);
      return true;
   }
   if (intr->intrinsic != nir_intrinsic_image_atomic_swap || intr->num_components != 1)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *cmp = intr->src[3].ssa, *val = intr->src[4].ssa;
   nir_src_rewrite(&intr->src[3], nir_vec2(b, cmp, val));
   nir_src_rewrite(&intr->src[4], nir_vec2(b, val, val));
   intr->num_components = 2;
   intr->def.num_components = 2;
   b->cursor = nir_after_instr(&intr->instr);
   nir_def *r = nir_channel(b, &intr->def, 0);
   nir_def_rewrite_uses_after(&intr->def, r);
   return true;
}

/* Rehace el deref d sobre var; si ind no es NULL, ese paso (un índice dinámico) pasa a ser el elemento k */
static nir_deref_instr *
tvk_rehacer_deref(nir_builder *b, nir_deref_instr *d, nir_variable *var, nir_deref_instr *ind, unsigned k)
{
   if (d->deref_type == nir_deref_type_var)
      return nir_build_deref_var(b, var);
   nir_deref_instr *p = tvk_rehacer_deref(b, nir_deref_instr_parent(d), var, ind, k);
   if (d->deref_type == nir_deref_type_struct)
      return nir_build_deref_struct(b, p, d->strct.index);
   if (d == ind)
      return nir_build_deref_array_imm(b, p, k);
   return nir_build_deref_array(b, p, d->arr.index.ssa);
}

/* valor en el centro + derivadas por el desplazamiento (sin ffma: nv50 no la tiene y from_nir aborta) */
static nir_def *
tvk_interp_desplazado(nir_builder *b, nir_deref_instr *d, nir_def *off)
{
   nir_def *v = nir_load_deref(b, d);
   return nir_fadd(b, v, nir_fadd(b, nir_fmul(b, nir_ddx(b, v), nir_channel(b, off, 0)),
                                  nir_fmul(b, nir_ddy(b, v), nir_channel(b, off, 1))));
}

/* interpolateAtSample/AtOffset: from_nir usa PIXLD e interpolación con desplazamiento, que nv50 no tiene (abortaba o
 * daba basura). Valor en el centro + derivadas por el desplazamiento (la posición de la muestra está en AUX) */
struct tvk_interp_at {
   struct hash_table *copias;
   bool por_muestra;
};

static bool
tvk_lower_interp_at_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_interp_deref_at_sample &&
       intr->intrinsic != nir_intrinsic_interp_deref_at_offset)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *off;
   if (intr->intrinsic == nir_intrinsic_interp_deref_at_offset) {
      off = intr->src[1].ssa;
   } else {
      nir_def *pos = nir_load_ubo(b, 2, 32, nir_imm_int(b, 15),
                                  nir_iadd_imm(b, nir_imul_imm(b, intr->src[1].ssa, 8), TVK_CB_AUX_SAMPLE_OFFSET),
                                  .align_mul = 8, .align_offset = 0, .range_base = 0, .range = ~0);
      off = nir_fadd_imm(b, pos, -0.5f);
   }
   /* centroid/sample no cuentan: se lee una copia de la variable sin ellos (from_nir la interpola en el centro
    * con el modo explícito de su barycentric; tvk_compile_fs le da el mismo driver_location) */
   nir_deref_instr *d = nir_src_as_deref(intr->src[0]);
   nir_variable *var = nir_deref_instr_get_variable(d);
   struct tvk_interp_at *ia = data;
   /* con minSampleShading las entradas se interpolan en la muestra actual (force_persample_interp): el
    * desplazamiento se cuenta desde ella y no desde el centro */
   if (ia->por_muestra)
      off = nir_fsub(b, off, nir_fadd_imm(b, nir_load_sample_pos(b), -0.5f));
   nir_variable *lee = var;
   if (var && (var->data.centroid || var->data.sample)) {
      struct hash_table *copias = ia->copias;
      struct hash_entry *he = _mesa_hash_table_search(copias, var);
      nir_variable *c;
      if (he) {
         c = he->data;
      } else {
         c = nir_variable_clone(var, b->shader);
         c->data.centroid = c->data.sample = false;
         nir_shader_add_variable(b->shader, c);
         _mesa_hash_table_insert(copias, var, c);
      }
      lee = c;
   }
   /* un índice dinámico en el array de entradas puede variar dentro del quad (nonuniform): las derivadas se
    * calculan para cada elemento en todos los píxeles y luego se escoge (en una rama de un if, como lo dejaría
    * nir_lower_indirect_derefs_to_if_else_trees, faltarían los vecinos) */
   nir_deref_instr *ind = NULL;
   for (nir_deref_instr *e = d; e->deref_type != nir_deref_type_var; e = nir_deref_instr_parent(e))
      if (e->deref_type == nir_deref_type_array && !nir_src_is_const(e->arr.index) &&
          glsl_type_is_array(nir_deref_instr_parent(e)->type))
         ind = e;
   nir_def *r;
   if (!lee) {
      r = tvk_interp_desplazado(b, d, off);
   } else if (!ind) {
      r = tvk_interp_desplazado(b, tvk_rehacer_deref(b, d, lee, NULL, 0), off);
   } else {
      nir_def *i = ind->arr.index.ssa;
      const unsigned n = glsl_get_length(nir_deref_instr_parent(ind)->type);
      r = tvk_interp_desplazado(b, tvk_rehacer_deref(b, d, lee, ind, 0), off);
      for (unsigned k = 1; k < n; k++)
         r = nir_bcsel(b, nir_ieq_imm(b, i, k), tvk_interp_desplazado(b, tvk_rehacer_deref(b, d, lee, ind, k), off), r);
   }
   nir_def_replace(&intr->def, r);
   return true;
}

/* nv50 solo sabe leer el grupo y el hilo local: el ID global se calcula */
static bool
tvk_lower_global_id_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   nir_def *v;
   b->cursor = nir_before_instr(&intr->instr);
   switch (intr->intrinsic) {
   case nir_intrinsic_load_base_global_invocation_id:
   case nir_intrinsic_load_base_workgroup_id:
      v = nir_imm_zero(b, intr->def.num_components, intr->def.bit_size);
      break;
   case nir_intrinsic_load_global_invocation_id: {
      nir_def *wg = nir_load_workgroup_id(b);
      nir_def *size = nir_imm_ivec3(b, b->shader->info.workgroup_size[0],
                                    b->shader->info.workgroup_size[1],
                                    b->shader->info.workgroup_size[2]);
      v = nir_iadd(b, nir_imul(b, wg, size), nir_load_local_invocation_id(b));
      if (intr->def.bit_size == 64)
         v = nir_u2u64(b, v);
      break;
   }
   default:
      return false;
   }
   nir_def_rewrite_uses(&intr->def, v);
   nir_instr_remove(&intr->instr);
   return true;
}

/* DispatchBase: gl_WorkGroupID lleva la base, que va en el AUX (se escribe en cada dispatch) */
static bool
tvk_lower_base_wg_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_workgroup_id)
      return false;
   b->cursor = nir_after_instr(&intr->instr);
   nir_def *base = nir_load_ubo(b, 3, 32, nir_imm_int(b, 15), nir_imm_int(b, TVK_CB_AUX_BASE_WG_OFFSET),
                                .align_mul = 16, .align_offset = 0, .range_base = 0, .range = ~0);
   nir_def *v = nir_iadd(b, &intr->def, nir_trim_vector(b, base, intr->def.num_components));
   nir_def_rewrite_uses_after(&intr->def, v);
   return true;
}

/* Subgrupos de 1 invocación (nv50 no tiene vote ni ballot): las operaciones básicas son triviales.
 * gl_SubgroupID = gl_LocalInvocationIndex, que también se baja aquí. */
static bool
tvk_lower_subgroup_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   nir_def *v;
   b->cursor = nir_before_instr(&intr->instr);
   switch (intr->intrinsic) {
   case nir_intrinsic_elect:
      v = nir_imm_true(b);
      break;
   case nir_intrinsic_load_subgroup_size:
      v = nir_imm_int(b, 1);
      break;
   case nir_intrinsic_load_subgroup_invocation:
      v = nir_imm_int(b, 0);
      break;
   case nir_intrinsic_load_subgroup_id:
   case nir_intrinsic_load_local_invocation_index:   /* el codegen nv50 no lo tiene */
   case nir_intrinsic_load_num_subgroups: {
      const uint16_t *s = b->shader->info.workgroup_size;
      if (intr->intrinsic == nir_intrinsic_load_num_subgroups) {
         v = nir_imm_int(b, s[0] * s[1] * s[2]);
      } else {
         nir_def *id = nir_load_local_invocation_id(b);
         v = nir_iadd(b, nir_channel(b, id, 0),
                      nir_imul_imm(b, nir_iadd(b, nir_channel(b, id, 1),
                                               nir_imul_imm(b, nir_channel(b, id, 2), s[1])), s[0]));
      }
      break;
   }
   case nir_intrinsic_barrier:
      /* subgroupBarrier: un subgrupo es una invocación; queda la barrera de memoria */
      if (nir_intrinsic_execution_scope(intr) == SCOPE_SUBGROUP) {
         nir_intrinsic_set_execution_scope(intr, SCOPE_NONE);
         return true;
      }
      return false;
   default:
      return false;
   }
   nir_def_replace(&intr->def, v);
   return true;
}

/* Constantes de empuje → c0; memoria compartida desplazada tras los datos del grid */
static bool
tvk_lower_push_shared_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   switch (intr->intrinsic) {
   case nir_intrinsic_load_push_constant: {
      b->cursor = nir_before_instr(&intr->instr);
      nir_def *off = nir_iadd_imm(b, intr->src[0].ssa, nir_intrinsic_base(intr));
      nir_def *v = nir_load_ubo(b, intr->def.num_components, intr->def.bit_size,
                                nir_imm_int(b, 0), off,
                                .align_mul = 4, .align_offset = 0,
                                .range_base = 0, .range = TVK_MAX_PUSH);
      nir_def_rewrite_uses(&intr->def, v);
      nir_instr_remove(&intr->instr);
      return true;
   }
   /* el codegen nv50 no tiene registro para estos: van en el AUX (c15), escritos en cada draw */
   case nir_intrinsic_load_first_vertex:
   case nir_intrinsic_load_base_vertex:
   case nir_intrinsic_load_base_instance:
   case nir_intrinsic_load_draw_id:
   case nir_intrinsic_load_view_index: {
      b->cursor = nir_before_instr(&intr->instr);
      unsigned k = intr->intrinsic == nir_intrinsic_load_base_instance ? 1 :
                   intr->intrinsic == nir_intrinsic_load_draw_id ? 2 :
                   intr->intrinsic == nir_intrinsic_load_view_index ? 3 : 0;
      nir_def *v = nir_load_ubo(b, 1, 32, nir_imm_int(b, 15), nir_imm_int(b, TVK_CB_AUX_DRAW_OFFSET + k * 4),
                                .align_mul = 4, .align_offset = 0,
                                .range_base = 0, .range = ~0);
      nir_def_rewrite_uses(&intr->def, v);
      nir_instr_remove(&intr->instr);
      return true;
   }
   case nir_intrinsic_load_shared:
   case nir_intrinsic_shared_atomic:
   case nir_intrinsic_shared_atomic_swap:
   case nir_intrinsic_store_shared: {
      unsigned src = intr->intrinsic == nir_intrinsic_store_shared ? 1 : 0;
      b->cursor = nir_before_instr(&intr->instr);
      nir_def *off = nir_iadd_imm(b, intr->src[src].ssa,
                                  TVK_SHARED_BASE + nir_intrinsic_base(intr));
      nir_src_rewrite(&intr->src[src], off);
      nir_intrinsic_set_base(intr, 0);
      return true;
   }
   default:
      return false;
   }
}

static void
tvk_shared_type_info(const struct glsl_type *type, unsigned *size, unsigned *align)
{
   glsl_get_natural_size_align_bytes(type, size, align);
}

/* El hardware solo tiene desplazamientos de textura inmediatos: los calculados van a la coordenada */
static bool
tvk_offset_no_inmediato(const nir_instr *instr, const void *data)
{
   if (instr->type != nir_instr_type_tex)
      return false;
   nir_tex_instr *tex = nir_instr_as_tex(instr);
   int i = nir_tex_instr_src_index(tex, nir_tex_src_offset);
   return i >= 0 && !nir_src_is_const(tex->src[i].src);
}

/* robustBufferAccess en los SSBO: el hardware ya no deja pasar de la ranura g[], pero cada acceso fuera
 * salta como trampa (TRAP_MP GLOBAL_LIMIT_READ en el dmesg); se acotan en el shader con el tamaño de AUX */
static bool
tvk_robust_filter(const nir_intrinsic_instr *intr, const void *data)
{
   switch (intr->intrinsic) {
   case nir_intrinsic_store_ssbo:
   case nir_intrinsic_ssbo_atomic:
   case nir_intrinsic_ssbo_atomic_swap:
      return true;
   default:
      return false;
   }
}

/* Lecturas de SSBO acotadas (robustBufferAccess2): dentro de un if, para no tocar la memoria (que daría trampa, y
 * con un descriptor nulo no hay), y 0 fuera. nir_lower_robust_access en cambio lee el desplazamiento 0. */
static bool
tvk_robust_load_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_ssbo)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   const unsigned bytes = intr->def.num_components * intr->def.bit_size / 8;
   nir_def *size = nir_get_ssbo_size(b, 32, intr->src[0].ssa);
   nir_def *valid = nir_ult(b, nir_iadd_imm(b, intr->src[1].ssa, bytes - 1), size);
   nir_def *zero = nir_imm_zero(b, intr->def.num_components, intr->def.bit_size);
   nir_push_if(b, valid);
   nir_instr *copia = nir_instr_clone(b->shader, &intr->instr);
   nir_builder_instr_insert(b, copia);
   nir_pop_if(b, NULL);
   nir_def *r = nir_if_phi(b, &nir_instr_as_intrinsic(copia)->def, zero);
   nir_def_rewrite_uses(&intr->def, r);
   nir_instr_remove(&intr->instr);
   return true;
}

static bool
tvk_robust_img_filter(const nir_intrinsic_instr *intr, const void *data)
{
   switch (intr->intrinsic) {
   case nir_intrinsic_image_deref_load:
   case nir_intrinsic_image_deref_store:
   case nir_intrinsic_image_deref_atomic:
   case nir_intrinsic_image_deref_atomic_swap:
      return true;
   default:
      return false;
   }
}

/* nir_lower_robust_access compara la coordenada entera (4 componentes) con el tamaño (las que tenga, la última
 * repetida): las componentes de relleno, indefinidas, pasan a 0 */
static bool
tvk_coord_ceros_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (!tvk_robust_img_filter(intr, NULL))
      return false;
   const unsigned n = nir_image_intrinsic_coord_components(intr);
   nir_def *c = intr->src[1].ssa;
   if (n >= c->num_components)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def *comp[NIR_MAX_VEC_COMPONENTS];
   for (unsigned i = 0; i < c->num_components; i++)
      comp[i] = i < n ? nir_channel(b, c, i) : nir_imm_intN_t(b, 0, c->bit_size);
   nir_src_rewrite(&intr->src[1], nir_vec(b, comp, c->num_components));
   return true;
}

/* UBO y SSBO con índice de buffer calculado: la ranura c[] o g[] va en la instrucción */
struct tvk_buf_dyn {
   nir_intrinsic_instr *intr;
   unsigned base;
};

static nir_def *
tvk_buf_emite(nir_builder *b, unsigned i, void *data)
{
   struct tvk_buf_dyn *d = data;
   nir_def *idx = nir_imm_int(b, d->base + i);
   nir_intrinsic_instr *c = nir_instr_as_intrinsic(nir_instr_clone(b->shader, &d->intr->instr));
   nir_builder_instr_insert(b, &c->instr);
   nir_src_rewrite(nir_get_io_index_src(c), idx);
   return nir_intrinsic_infos[c->intrinsic].has_dest ? &c->def : NULL;
}

static bool
tvk_lower_buf_dyn_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   const struct tvk_shader *sh = data;
   unsigned base, n;
   switch (intr->intrinsic) {
   case nir_intrinsic_load_ubo:
      base = 1;   /* c0: constantes de empuje */
      n = sh->ubo_count;
      break;
   case nir_intrinsic_load_ssbo:
   case nir_intrinsic_store_ssbo:
   case nir_intrinsic_ssbo_atomic:
   case nir_intrinsic_ssbo_atomic_swap:
   case nir_intrinsic_get_ssbo_size:
      base = 0;
      n = sh->ssbo_count;
      break;
   default:
      return false;
   }
   nir_src *src = nir_get_io_index_src(intr);
   if (!src || nir_src_is_const(*src) || !n)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   struct tvk_buf_dyn d = { intr, base };
   nir_def *idx = nir_iadd_imm(b, src->ssa, -(int)base);
   nir_def *r = tvk_cadena(b, idx, 0, n, tvk_buf_emite, &d);
   if (r)
      nir_def_rewrite_uses(&intr->def, r);
   nir_instr_remove(&intr->instr);
   return true;
}

/* ---- Lo mismo para buffers: un árbol por índice dinámico y clase ----
 * Los accesos dinámicos a buffers (load/store/atómicos sobre ubo/ssbo) comparten cadena cuando
 * comparten el valor SSA del índice y la clase (base y nº de buffers de la clase). A diferencia
 * de las texturas, los buffers se escriben: un grupo de lecturas se cierra ante cualquier
 * escritura o atómico ajeno (y ante texturas, llamadas, barreras y demás accesos a memoria), y
 * un grupo de escrituras/atómicos se cierra ante cualquier otro acceso a memoria ajeno, para que
 * ningún acceso cambie de sitio respecto a otro con el que pueda aliasar. Dentro del grupo el
 * orden se conserva: en cada hoja los accesos se emiten en su orden original, y solo una hoja se
 * ejecuta. El índice ajustado (src - base) se calcula una sola vez por grupo.
 * TVK_GROUP=0 lo apaga. Si un bloque desborda la tabla de grupos, todo el shader vuelve al
 * camino por instrucción. */

struct tvk_buf_grupo {
   nir_intrinsic_instr *m[TVK_GRP_MAX];
   unsigned n;
   nir_def *clave; /* valor SSA del índice */
   unsigned base, count;
   bool escribe;
};

static void
tvk_buf_grupo_emite(nir_builder *b, unsigned i, void *data, nir_def **outs)
{
   struct tvk_buf_grupo *g = data;
   nir_def *idx = nir_imm_int(b, g->base + i); /* antes de las copias, que lo usan */
   for (unsigned k = 0; k < g->n; k++) {
      nir_intrinsic_instr *c = nir_instr_as_intrinsic(nir_instr_clone(b->shader, &g->m[k]->instr));
      nir_builder_instr_insert(b, &c->instr);
      nir_src_rewrite(nir_get_io_index_src(c), idx);
      outs[k] = nir_intrinsic_infos[c->intrinsic].has_dest ? &c->def : NULL;
   }
}

/* Clase del acceso: base de su clase (1 ubo, 0 ssbo), o -1 si no es un acceso a buffer con
 * índice. *escribe dice si escribe o es atómico. */
static int
tvk_buf_clase(nir_intrinsic_instr *intr, bool *escribe)
{
   *escribe = false;
   switch (intr->intrinsic) {
   case nir_intrinsic_load_ubo:
      return 1;
   case nir_intrinsic_load_ssbo:
   case nir_intrinsic_get_ssbo_size:
      return 0;
   case nir_intrinsic_store_ssbo:
   case nir_intrinsic_ssbo_atomic:
   case nir_intrinsic_ssbo_atomic_swap:
      *escribe = true;
      return 0;
   default:
      return -1;
   }
}

/* ¿Puede esta instrucción observar o cambiar memoria (o sincronizar) de forma que adelantar un
 * acceso a buffer a través de ella cambie el resultado? Las constantes push se leen de memoria
 * de solo lectura durante la ejecución: no cuentan. */
static bool
tvk_buf_peligro(nir_instr *instr)
{
   if (instr->type == nir_instr_type_tex || instr->type == nir_instr_type_call)
      return true;
   if (instr->type != nir_instr_type_intrinsic)
      return false;
   nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
   bool escribe;
   if (tvk_buf_clase(intr, &escribe) >= 0)
      return false; /* los propios accesos a buffer se tratan aparte */
   return intr->intrinsic != nir_intrinsic_load_push_constant;
}

static bool
tvk_buf_lista(nir_intrinsic_instr *intr, struct hash_table *defmap, struct hash_table *pos, nir_instr *ancla)
{
   nir_src *io = nir_get_io_index_src(intr);
   for (unsigned s = 0; s < nir_intrinsic_infos[intr->intrinsic].num_srcs; s++) {
      if (&intr->src[s] == io)
         continue;
      if (!tvk_def_lista(intr->src[s].ssa, defmap, pos, ancla))
         return false;
   }
   return true;
}

/* Sube al ancla las constantes que los miembros del grupo usan y están definidas después. */
static void
tvk_buf_hoist(nir_builder *b, struct hash_table *defmap, struct hash_table *pos, struct tvk_buf_grupo *g)
{
   nir_def *viejos[TVK_GRP_MAX * 8], *nuevos[TVK_GRP_MAX * 8];
   unsigned nv = 0;
   b->cursor = nir_before_instr(&g->m[0]->instr);
   for (unsigned k = 0; k < g->n; k++) {
      nir_intrinsic_instr *intr = g->m[k];
      nir_src *io = nir_get_io_index_src(intr);
      for (unsigned s = 0; s < nir_intrinsic_infos[intr->intrinsic].num_srcs; s++) {
         if (&intr->src[s] == io)
            continue;
         nir_def *nd = tvk_const_hoisted(b, defmap, pos, &g->m[0]->instr,
                                         intr->src[s].ssa, viejos, nuevos, &nv);
         if (nd != intr->src[s].ssa)
            nir_src_rewrite(&intr->src[s], nd);
      }
   }
}

#define TVK_BUF_GRUPOS 512

static int
tvk_lower_buf_bloque(nir_builder *b, nir_shader *nir, nir_block *block,
                     const struct tvk_shader *sh, bool agrupar)
{
   struct hash_table *pos = _mesa_pointer_hash_table_create(NULL);
   struct hash_table *defmap = _mesa_pointer_hash_table_create(NULL);
   uintptr_t np = 0;
   nir_foreach_instr(instr, block) {
      _mesa_hash_table_insert(pos, instr, (void *)(++np));
      nir_def *df = nir_instr_def(instr);
      if (df)
         _mesa_hash_table_insert(defmap, df, instr);
   }
   struct tvk_buf_grupo *grupos = ralloc_array(nir, struct tvk_buf_grupo, TVK_BUF_GRUPOS);
   unsigned ng = 0;
   int abierto = -1; /* grupo que aún acepta miembros, o -1 */
   bool progreso = false, desborda = false;
   nir_foreach_instr(instr, block) {
      if (instr->type != nir_instr_type_intrinsic) {
         if (tvk_buf_peligro(instr))
            abierto = -1;
         continue;
      }
      nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
      bool escribe;
      int base = tvk_buf_clase(intr, &escribe);
      if (base < 0) {
         if (tvk_buf_peligro(instr))
            abierto = -1;
         continue;
      }
      nir_src *io = nir_get_io_index_src(intr);
      unsigned count = base ? sh->ubo_count : sh->ssbo_count;
      if (!count || nir_src_is_const(*io)) {
         abierto = -1; /* sin cadena, pero toca memoria: cierra el grupo abierto */
         continue;
      }
      progreso = true;
      struct tvk_buf_grupo *g = NULL;
      if (agrupar && abierto >= 0) {
         struct tvk_buf_grupo *a = &grupos[abierto];
         if (a->n < TVK_GRP_MAX && a->clave == io->ssa && a->base == (unsigned)base &&
             a->count == count && a->escribe == escribe &&
             tvk_buf_lista(intr, defmap, pos, &a->m[0]->instr))
            g = a;
      }
      if (!g) {
         if (ng == TVK_BUF_GRUPOS) {
            desborda = true;
            break;
         }
         g = &grupos[ng++];
         memset(g, 0, sizeof(*g));
         g->clave = io->ssa;
         g->base = base;
         g->count = count;
         g->escribe = escribe;
         abierto = (int)(ng - 1);
      }
      g->m[g->n++] = intr;
   }
   if (!desborda) {
      for (unsigned i = 0; i < ng; i++) {
         struct tvk_buf_grupo *g = &grupos[i];
         nir_def *res[TVK_GRP_MAX];
         tvk_buf_hoist(b, defmap, pos, g);
         b->cursor = nir_before_instr(&g->m[0]->instr);
         nir_def *ajustado = nir_iadd_imm(b, g->clave, -(int)g->base);
         tvk_cadena_multi(b, ajustado, 0, g->count, tvk_buf_grupo_emite, g, g->n, res);
         for (unsigned k = 0; k < g->n; k++) {
            if (res[k])
               nir_def_rewrite_uses(&g->m[k]->def, res[k]);
            nir_instr_remove(&g->m[k]->instr);
         }
      }
   }
   _mesa_hash_table_destroy(pos, NULL);
   _mesa_hash_table_destroy(defmap, NULL);
   return desborda ? -1 : (int)progreso;
}

static bool
tvk_lower_buf_agrupado(nir_shader *nir, const struct tvk_shader *sh)
{
   const char *e = getenv("TVK_GROUP");
   const bool agrupar = !e || strcmp(e, "0");
   bool progreso = false;
   nir_foreach_function_impl(impl, nir) {
      nir_builder b = nir_builder_create(impl);
      bool p = false;
      nir_foreach_block(block, impl) {
         int r = tvk_lower_buf_bloque(&b, nir, block, sh, agrupar);
         if (r < 0)
            return nir_shader_intrinsics_pass(nir, tvk_lower_buf_dyn_instr,
                                              nir_metadata_none, (void *)sh);
         p |= r;
      }
      progreso |= nir_progress(p, impl, nir_metadata_none);
   }
   return progreso;
}

/* SSBO en un shader gráfico (no hay memoria global fuera del cálculo): cada palabra con texelFetch de la textura
 * de buffer R32UI de su memoria, desde el desplazamiento del descriptor (AUX); fuera del rango da 0. Escrituras y
 * atómicos no se pueden (vertexPipelineStoresAndAtomics y fragmentStoresAndAtomics están apagadas). */
static nir_def *
tvk_ssbo_palabra(nir_builder *b, unsigned unit, nir_def *coord)
{
   nir_tex_instr *tex = nir_tex_instr_create(b->shader, 1);
   tex->op = nir_texop_txf;
   tex->sampler_dim = GLSL_SAMPLER_DIM_BUF;
   tex->dest_type = nir_type_uint32;
   tex->coord_components = 1;
   tex->texture_index = unit;
   tex->sampler_index = unit;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, coord);
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(b, &tex->instr);
   return nir_channel(b, &tex->def, 0);
}

static bool
tvk_lower_ssbo_gfx_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   const struct tvk_shader *sh = data;
   switch (intr->intrinsic) {
   case nir_intrinsic_load_ssbo:
   case nir_intrinsic_get_ssbo_size:
   case nir_intrinsic_store_ssbo:
   case nir_intrinsic_ssbo_atomic:
   case nir_intrinsic_ssbo_atomic_swap:
      break;
   default:
      return false;
   }
   b->cursor = nir_before_instr(&intr->instr);
   const unsigned stage = b->shader->info.stage == MESA_SHADER_VERTEX ? 0 :
                          b->shader->info.stage == MESA_SHADER_GEOMETRY ? 1 : 2;
   nir_src *isrc = nir_get_io_index_src(intr);
   const unsigned i = nir_src_is_const(*isrc) ? nir_src_as_uint(*isrc) : TVK_MAX_SSBOS;
   const unsigned unit = i < TVK_MAX_SSBOS ? sh->ssbo_unit[i] : 0xff;
   nir_def *res = NULL;
   if (intr->intrinsic == nir_intrinsic_load_ssbo || intr->intrinsic == nir_intrinsic_get_ssbo_size) {
      if (unit == 0xff || (intr->intrinsic == nir_intrinsic_load_ssbo && intr->def.bit_size != 32)) {
         mesa_logw_once("tesla: SSBO de un shader gráfico sin unidad de textura o de %u bits",
                        intr->def.bit_size);
         res = nir_imm_zero(b, intr->def.num_components, intr->def.bit_size);
      } else {
         nir_def *info = nir_load_ubo(b, 2, 32, nir_imm_int(b, 15), nir_imm_int(b, TVK_CB_AUX_SSBO(stage, i)),
                                      .align_mul = 8, .align_offset = 0, .range_base = 0, .range = ~0);
         nir_def *base = nir_channel(b, info, 0), *size = nir_channel(b, info, 1);
         if (intr->intrinsic == nir_intrinsic_get_ssbo_size) {
            res = size;
         } else {
            nir_def *c[NIR_MAX_VEC_COMPONENTS];
            for (unsigned k = 0; k < intr->def.num_components; k++) {
               nir_def *byte = nir_iadd_imm(b, intr->src[1].ssa, 4 * k);
               nir_def *v = tvk_ssbo_palabra(b, unit, nir_iadd(b, base, nir_ushr_imm(b, byte, 2)));
               c[k] = nir_bcsel(b, nir_ult(b, byte, size), v, nir_imm_int(b, 0));
            }
            res = nir_vec(b, c, intr->def.num_components);
         }
      }
   } else {
      mesa_logw_once("tesla: escritura o atómico de SSBO en un shader gráfico (no se puede)");
      if (nir_intrinsic_infos[intr->intrinsic].has_dest)
         res = nir_imm_zero(b, intr->def.num_components, intr->def.bit_size);
   }
   if (res)
      nir_def_rewrite_uses(&intr->def, res);
   nir_instr_remove(&intr->instr);
   return true;
}

/* findMSB/findLSB (y la división de 64 bits de nir_lower_int64): Tesla no tiene BFIND y NIR solo sabe bajar
 * ufind_msb a uclz o a find_msb_rev, que tampoco tiene. Búsqueda binaria en 5 pasos; 0 → -1. */
static nir_def *
tvk_ufind_msb(nir_builder *b, nir_def *x)
{
   nir_def *r = nir_imm_int(b, 0), *v = x;
   for (unsigned s = 16; s; s >>= 1) {
      nir_def *c = nir_uge_imm(b, v, 1u << s);
      v = nir_bcsel(b, c, nir_ushr_imm(b, v, s), v);
      r = nir_bcsel(b, c, nir_iadd_imm(b, r, s), r);
   }
   return nir_bcsel(b, nir_ieq_imm(b, x, 0), nir_imm_int(b, -1), r);
}

static bool
tvk_lower_find_msb_instr(nir_builder *b, nir_instr *instr, void *data)
{
   if (instr->type != nir_instr_type_alu)
      return false;
   nir_alu_instr *alu = nir_instr_as_alu(instr);
   if ((alu->op != nir_op_ufind_msb && alu->op != nir_op_ifind_msb && alu->op != nir_op_find_lsb) ||
       nir_src_bit_size(alu->src[0].src) != 32)
      return false;
   b->cursor = nir_before_instr(instr);
   nir_def *x = nir_ssa_for_alu_src(b, alu, 0);
   if (alu->op == nir_op_ifind_msb)   /* negativos: el primer 0 desde arriba */
      x = nir_bcsel(b, nir_ilt_imm(b, x, 0), nir_inot(b, x), x);
   else if (alu->op == nir_op_find_lsb)
      x = nir_iand(b, x, nir_ineg(b, x));
   nir_def_replace(&alu->def, tvk_ufind_msb(b, x));
   return true;
}

static bool
tvk_lower_helper_instr(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_helper_invocation)
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def_replace(&intr->def, nir_imm_false(b));
   return true;
}


static void
tvk_lower_nir(nir_shader *nir, const struct tvk_slot_map *map, bool robust_ssbo, bool robust_img, unsigned fast)
{
   /* robustImageAccess: el hardware no comprueba los límites de las superficies (g[] o TIC); cada acceso a una
    * imagen se compara con su tamaño (las lecturas de fuera dan 0, las escrituras se descartan) */
   if (robust_img) {
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_coord_ceros_instr, nir_metadata_control_flow, NULL);
      NIR_PASS(_, nir, nir_lower_robust_access, tvk_robust_img_filter, NULL);
   }

   /* demote: el hardware no sabe si un hilo es ayudante; se lleva en una variable, que empieza en falso (nv50 no
    * distingue los ayudantes de verdad, como en GL; el emisor no sabe leer SV_THREAD_KILL) */
   if (nir->info.stage == MESA_SHADER_FRAGMENT) {
      /* leer una salida (o1 = o0) es válido, pero el codegen toma load_output en el FS por leer el framebuffer (pide
       * LAYER y SAMPLE_INDEX, que nv50 no tiene): las salidas a temporales que se copian al final */
      /* terminateInvocation: demote y salir (el codegen no entiende halt: pasa a return, y los return a flujo) */
      bool term = false;
      NIR_PASS(term, nir, nir_lower_terminate_to_demote);
      if (term) {
         NIR_PASS(_, nir, nir_lower_halt_to_return);
         NIR_PASS(_, nir, nir_lower_returns);
      }
      struct tvk_interp_at ia = {
         .copias = _mesa_pointer_hash_table_create(NULL),
         .por_muestra = map->sh->gfx.min_sample_shading > 0.0f,
      };
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_interp_at_instr, nir_metadata_control_flow, &ia);
      _mesa_hash_table_destroy(ia.copias, NULL);
      NIR_PASS(_, nir, nir_lower_indirect_derefs_to_if_else_trees, nir_var_shader_in, UINT32_MAX);
      /* EarlyFragmentTests: la profundidad ya está probada y escrita antes del shader, así que lo que escriba en
       * gl_FragDepth se ignora (si se exportara, el hardware haría el test tarde con ese valor) */
      if (nir->info.fs.early_fragment_tests) {
         nir_foreach_shader_out_variable(var, nir) {
            if (var->data.location == FRAG_RESULT_DEPTH) {
               var->data.mode = nir_var_shader_temp;
               nir->info.outputs_written &= ~BITFIELD64_BIT(FRAG_RESULT_DEPTH);
            }
         }
         nir_fixup_deref_modes(nir);
      }
      NIR_PASS(_, nir, nir_lower_io_vars_to_temporaries, nir_shader_get_entrypoint(nir), nir_var_shader_out);
      NIR_PASS(_, nir, nir_lower_global_vars_to_local);
      NIR_PASS(_, nir, nir_lower_var_copies);
      NIR_PASS(_, nir, nir_lower_is_helper_invocation);
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_helper_instr, nir_metadata_control_flow, NULL);
   }
   /* variables globales del shader (shader_temp): el codegen solo baja las locales (function_temp); en cálculo
    * llegaban como store_deref y abortaba */
   NIR_PASS(_, nir, nir_lower_global_vars_to_local);
   /* Fold constants and drop dead branches before textures are expanded: every read whose texture
    * or sampler index still looks dynamic becomes one read per descriptor (15 x 16 for our Metal
    * layer). One of WindowServer's shaders reached 227,688 instructions that way (2026-12-28).
    * Compute keeps the old order: it compiles unoptimized when it uses global memory. */
   if (nir->info.stage != MESA_SHADER_COMPUTE) {
      bool progress;
      NIR_PASS(_, nir, nir_lower_vars_to_ssa);
      do {
         progress = false;
         NIR_PASS(progress, nir, nir_opt_copy_prop);
         NIR_PASS(progress, nir, nir_opt_remove_phis);
         NIR_PASS(progress, nir, nir_opt_cse);
         NIR_PASS(progress, nir, nir_opt_algebraic);
         NIR_PASS(progress, nir, nir_opt_constant_folding);
         NIR_PASS(progress, nir, nir_opt_dce);
         NIR_PASS(progress, nir, nir_opt_dead_cf);
      } while (progress);
   }
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_descriptors_instr,
            nir_metadata_control_flow, (void *)map);
   NIR_PASS(_, nir, tvk_lower_tex_agrupado, (void *)map);
   NIR_PASS(_, nir, nir_shader_instructions_pass, tvk_lower_gather_cmp_instr,
            nir_metadata_control_flow, map->sh);
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_image_instr,
            nir_metadata_control_flow, (void *)map);

   NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_push_const,
            nir_address_format_32bit_offset);
   NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_ubo | nir_var_mem_ssbo,
            nir_address_format_32bit_index_offset);
   if (robust_ssbo) {
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_robust_load_instr, nir_metadata_none, NULL);
      NIR_PASS(_, nir, nir_lower_robust_access, tvk_robust_filter, NULL);
   }
   NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_global,
            nir_address_format_64bit_global);
   if (fast) {
      /* Expose literal offsets in small loops before replacing global reads. */
      bool progress;
      do {
         progress = false;
         NIR_PASS(progress, nir, nir_opt_copy_prop);
         NIR_PASS(progress, nir, nir_opt_algebraic);
         NIR_PASS(progress, nir, nir_opt_constant_folding);
         NIR_PASS(progress, nir, nir_opt_dce);
         NIR_PASS(progress, nir, nir_opt_loop_unroll);
      } while (progress);
      /* Match consumers before replacing any 32-bit table words. */
      struct tvk_promotion pass = { map->sh, true, fast == 2 };
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_promote_constant,
               nir_metadata_control_flow, &pass);
      NIR_PASS(_, nir, nir_opt_dce);
      pass.table = false;
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_promote_constant,
               nir_metadata_control_flow, &pass);
      NIR_PASS(_, nir, nir_opt_dce);
   }
   memset(&tvk_loads, 0, sizeof(tvk_loads));
   if (map->global >= 0)
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_global_instr, nir_metadata_none, (void *)map);
   /* enteros de 64 bits → pares de 32 (quedan los pack/unpack, las constantes y las cargas de 64 bits) */
   NIR_PASS(_, nir, nir_lower_int64);
   /* The fetches that replaced buffer reads: join equal ones, and take those whose address does not change
    * out of loops. The default filter only moves what the loop would run anyway. */
   if (map->global_tex && map->global >= 0) {
      bool progress;
      do {
         progress = false;
         NIR_PASS(progress, nir, nir_opt_copy_prop);
         NIR_PASS(progress, nir, nir_opt_remove_phis);
         NIR_PASS(progress, nir, nir_opt_algebraic);
         NIR_PASS(progress, nir, nir_opt_constant_folding);
         NIR_PASS(progress, nir, nir_opt_cse);
         NIR_PASS(progress, nir, nir_opt_dce);
         NIR_PASS(progress, nir, nir_opt_dead_cf);
         NIR_PASS(progress, nir, nir_opt_loop_unroll);
      } while (progress);
      NIR_PASS(_, nir, nir_opt_licm, NULL);
      NIR_PASS(_, nir, nir_opt_cse);
   }
   /* bitfieldReverse y bitCount: las opciones de nv50 piden bajarlos, pero lo hace nir_lower_alu y el codegen no
    * la llama (en OpenGL no hacían falta: Tesla es GL 3.3) */
   NIR_PASS(_, nir, nir_lower_alu);
   NIR_PASS(_, nir, nir_shader_instructions_pass, tvk_lower_find_msb_instr, nir_metadata_control_flow, NULL);

   if (nir->info.stage == MESA_SHADER_COMPUTE) {
      if (!nir->info.shared_memory_explicit_layout)
         NIR_PASS(_, nir, nir_lower_vars_to_explicit_types, nir_var_mem_shared,
                  tvk_shared_type_info);
      NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_shared,
               nir_address_format_32bit_offset);
      /* zero_initialize_workgroup_memory: cada hilo pone a cero su parte y barrera; el paso usa
       * load_local_invocation_index, que hay que volver a bajar */
      if (nir->info.zero_initialize_shared_memory && nir->info.shared_size > 0) {
         nir->info.shared_size = align(nir->info.shared_size, 4);
         NIR_PASS(_, nir, nir_zero_initialize_shared_memory, nir->info.shared_size, 4);
         NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_subgroup_instr, nir_metadata_control_flow, NULL);
      }
   }

   NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_push_shared_instr,
            nir_metadata_control_flow, NULL);
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_global_id_instr,
            nir_metadata_control_flow, NULL);
   if (nir->info.stage == MESA_SHADER_COMPUTE)
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_base_wg_instr,
               nir_metadata_control_flow, NULL);

   NIR_PASS(_, nir, nir_opt_constant_folding);
   NIR_PASS(_, nir, tvk_lower_buf_agrupado, map->sh);
   if (nir->info.stage != MESA_SHADER_COMPUTE)
      NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_ssbo_gfx_instr, nir_metadata_control_flow,
               map->sh);
   /* textureGatherOffsets → cuatro gathers; desplazamientos calculados → coordenadas */
   const nir_lower_tex_options tex_opts = {
      .lower_tg4_offsets = true,
      .lower_offset_filter = tvk_offset_no_inmediato,
   };
   if (nir->info.stage != MESA_SHADER_COMPUTE || nir->info.num_textures) {
      bool progress = false;
      NIR_PASS(progress, nir, nir_lower_tex, &tex_opts);
      if (progress)
         NIR_PASS(_, nir, nir_opt_constant_folding);
   }
   NIR_PASS(_, nir, nir_opt_dce);
   NIR_PASS(_, nir, nir_remove_dead_variables,
            nir_var_shader_temp | nir_var_function_temp | nir_var_mem_shared |
            nir_var_mem_ubo | nir_var_mem_ssbo | nir_var_mem_push_const, NULL);

   /* el compilador nv50 pone las imágenes de almacenamiento tras los num_ssbos primeros g[] */
   nir->info.num_ssbos = nir->info.stage == MESA_SHADER_COMPUTE ? map->sh->ssbo_count : 0;

   /* E/S: el compilador usa driver_location como índice. En los vértices, el atributo i del
    * hardware = location i de Vulkan; el resto, por orden de location. */
   if (nir->info.stage == MESA_SHADER_VERTEX) {
      unsigned n = 0;
      nir_foreach_shader_in_variable(var, nir) {
         var->data.driver_location = var->data.location - VERT_ATTRIB_GENERIC0;
         n = MAX2(n, var->data.driver_location +
                     glsl_count_attribute_slots(var->type, true));
      }
      nir->num_inputs = n;
   } else if (nir->info.stage != MESA_SHADER_COMPUTE) {
      /* las copias sin centroid de interpolateAt* (misma location que otra entrada) comparten su ranura */
      nir_variable *copias[32];
      unsigned nc = 0;
      nir_foreach_shader_in_variable_safe(var, nir) {
         nir_foreach_shader_in_variable(o, nir) {
            if (o == var)
               break;
            if (o->data.location == var->data.location && o->data.location_frac == var->data.location_frac &&
                nc < ARRAY_SIZE(copias)) {
               exec_node_remove(&var->node);
               copias[nc++] = var;
               break;
            }
         }
      }
      nir_assign_io_var_locations(nir, nir_var_shader_in);
      for (unsigned i = 0; i < nc; i++) {
         nir_foreach_shader_in_variable(o, nir)
            if (o->data.location == copias[i]->data.location && o->data.location_frac == copias[i]->data.location_frac)
               copias[i]->data.driver_location = o->data.driver_location;
         nir_shader_add_variable(nir, copias[i]);
      }
   }
   if (nir->info.stage != MESA_SHADER_COMPUTE)
      nir_assign_io_var_locations(nir, nir_var_shader_out);
}

/* ---- Transform feedback ---- */

/* El estado de STRMOUT del último paso antes del rasterizado, a partir de las salidas de XFB del SPIR-V.
 * Con un solo buffer va intercalado (con el paso de Vulkan); con varios, separado: el hardware usa como
 * paso num_attribs·4, así que num_attribs = paso/4 y los huecos quedan sin atributo. */
static void
tvk_xfb_state(struct tvk_gfx_prog *prog, const nir_xfb_info *xfb, const struct nv50_ir_prog_info_out *po)
{
   if (!xfb || !xfb->output_count)
      return;
   unsigned base[4] = { 0 }, nb = util_last_bit(xfb->buffers_written);
   memset(prog->so_map, 0xff, sizeof(prog->so_map));
   prog->so_unico = util_bitcount(xfb->buffers_written) == 1;
   prog->so_hw0 = prog->so_unico ? ffs(xfb->buffers_written) - 1 : 0;
   if (prog->so_unico) {
      for (unsigned i = 0; i < xfb->output_count; i++) {
         const nir_xfb_output_info *o = &xfb->outputs[i];
         const unsigned end = o->offset / 4 - o->component_offset + util_last_bit(o->component_mask);
         prog->so_num_attribs[0] = MAX2(prog->so_num_attribs[0], end);
      }
      prog->so_ctrl = NV50_3D_STRMOUT_BUFFERS_CTRL_INTERLEAVED |
                      (MIN2(xfb->buffers[prog->so_hw0].stride, NV50_3D_STRMOUT_BUFFERS_CTRL_STRIDE__MAX - 4)
                       << NV50_3D_STRMOUT_BUFFERS_CTRL_STRIDE__SHIFT);
   } else {
      for (unsigned b = 0; b < nb; b++)
         if (xfb->buffers_written & (1 << b))
            prog->so_num_attribs[b] = MIN2(xfb->buffers[b].stride / 4, NV50_3D_STRMOUT_NUM_ATTRIBS__MAX);
      prog->so_ctrl = nb << NV50_3D_STRMOUT_BUFFERS_CTRL_SEPARATE__SHIFT;
   }
   for (unsigned b = 1; b < 4; b++)
      base[b] = align(base[b - 1] + prog->so_num_attribs[b - 1], 4);
   prog->so_map_size = MIN2(base[3] + prog->so_num_attribs[3], sizeof(prog->so_map));

   for (unsigned i = 0; i < xfb->output_count; i++) {
      const nir_xfb_output_info *o = &xfb->outputs[i];
      unsigned sn, si;
      tgsi_get_gl_varying_semantic(o->location, true, &sn, &si);
      unsigned r;
      for (r = 0; r < po->numOutputs; r++)
         if (po->out[r].sn == sn && po->out[r].si == si)
            break;
      if (r == po->numOutputs) {
         mesa_logw("tesla: salida de XFB %u sin registro", o->location);
         continue;
      }
      u_foreach_bit(c, o->component_mask) {
         const unsigned at = base[prog->so_unico ? 0 : o->buffer] + o->offset / 4 - o->component_offset + c;
         if (at < prog->so_map_size && (po->out[r].mask & (1 << c)))
            prog->so_map[at] = po->out[r].slot[c];
      }
   }
}

/* ---- Ranuras de varyings (nv50_program.c) ---- */

static inline unsigned
tvk_bitcount4(uint32_t v)
{
   return util_bitcount(v & 0xf);
}

static int
tvk_vertprog_assign_slots(struct nv50_ir_prog_info_out *info)
{
   struct tvk_gfx_prog *prog = info->driverPriv;
   unsigned i, n = 0, c;

   /* in[] and out[] hold TVK_MAX_VARYINGS entries and the linkage loops to in_nr/out_nr. A count past the tables
    * used to be stored as it came, so the linkage read beyond them (review 2027-01-01). Refuse the shader. */
   if (info->numInputs > TVK_MAX_VARYINGS || info->numOutputs > TVK_MAX_VARYINGS) {
      tvk_report("tvk: shader refused, %u inputs and %u outputs, the tables hold %u", info->numInputs,
                 info->numOutputs, TVK_MAX_VARYINGS);
      return -1;
   }
   for (i = 0; i < info->numInputs && i < 16; ++i) {
      prog->in[i] = (struct tvk_varying) {
         .id = i, .sn = info->in[i].sn, .si = info->in[i].si, .hw = n, .mask = info->in[i].mask,
      };
      prog->attrs[(4 * i) / 32] |= (uint32_t)info->in[i].mask << ((4 * i) % 32);
      for (c = 0; c < 4; ++c)
         if (info->in[i].mask & (1 << c))
            info->in[i].slot[c] = n++;
      if (info->in[i].sn == TGSI_SEMANTIC_PRIMID)
         prog->attrs[2] |= NV50_3D_VP_GP_BUILTIN_ATTR_EN_PRIMITIVE_ID;
   }
   prog->in_nr = info->numInputs;

   for (i = 0; i < info->numSysVals; ++i) {
      switch (info->sv[i].sn) {
      case SYSTEM_VALUE_INSTANCE_ID:
         prog->attrs[2] |= NV50_3D_VP_GP_BUILTIN_ATTR_EN_INSTANCE_ID;
         break;
      case SYSTEM_VALUE_VERTEX_ID:
         prog->attrs[2] |= NV50_3D_VP_GP_BUILTIN_ATTR_EN_VERTEX_ID;
         prog->attrs[2] |= NV50_3D_VP_GP_BUILTIN_ATTR_EN_VERTEX_ID_DRAW_ARRAYS_ADD_START;
         break;
      case SYSTEM_VALUE_PRIMITIVE_ID:
         prog->attrs[2] |= NV50_3D_VP_GP_BUILTIN_ATTR_EN_PRIMITIVE_ID;
         break;
      default:
         break;
      }
   }
   /* sin entradas el hardware no dibuja: se finge la primera */
   if (!prog->attrs[0] && !prog->attrs[1] && !prog->attrs[2])
      prog->attrs[0] |= 0xf;

   if (info->io.vertexId < info->numSysVals)
      info->sv[info->io.vertexId].slot[0] = n++;
   if (info->io.instanceId < info->numSysVals)
      info->sv[info->io.instanceId].slot[0] = n++;

   n = 0;
   for (i = 0; i < info->numOutputs && i < 16; ++i) {
      switch (info->out[i].sn) {
      case TGSI_SEMANTIC_PSIZE:
         prog->psiz = i;
         break;
      case TGSI_SEMANTIC_CLIPDIST:
         prog->clpd[info->out[i].si] = n;
         break;
      case TGSI_SEMANTIC_BCOLOR:
         prog->bfc[info->out[i].si] = i;
         break;
      case TGSI_SEMANTIC_LAYER:
         prog->has_layer = true;
         prog->layerid = n;
         break;
      case TGSI_SEMANTIC_VIEWPORT_INDEX:
         prog->has_viewport = true;
         prog->viewportid = n;
         break;
      default:
         break;
      }
      prog->out[i] = (struct tvk_varying) {
         .id = i, .sn = info->out[i].sn, .si = info->out[i].si, .hw = n, .mask = info->out[i].mask,
      };
      for (c = 0; c < 4; ++c)
         if (info->out[i].mask & (1 << c))
            info->out[i].slot[c] = n++;
   }
   prog->out_nr = info->numOutputs;
   prog->max_out = MAX2(n, 1);
   if (prog->psiz < info->numOutputs)
      prog->psiz = prog->out[prog->psiz].hw;
   return 0;
}

static int
tvk_fragprog_assign_slots(struct nv50_ir_prog_info_out *info)
{
   struct tvk_gfx_prog *prog = info->driverPriv;
   unsigned i, n, m, c, nvary, nflat, nintp = 0;

   /* entradas no planas primero; la posición no va en el RESULT_MAP */
   for (m = 0, i = 0; i < info->numInputs; ++i) {
      if (info->in[i].sn != TGSI_SEMANTIC_POSITION)
         m += info->in[i].flat ? 0 : 1;
   }
   for (n = 0, i = 0; i < info->numInputs; ++i) {
      if (info->in[i].sn == TGSI_SEMANTIC_POSITION) {
         prog->interp |= info->in[i].mask << 24;
         for (c = 0; c < 4; ++c)
            if (info->in[i].mask & (1 << c))
               info->in[i].slot[c] = nintp++;
      } else {
         unsigned j = info->in[i].flat ? m++ : n++;
         if (j >= TVK_MAX_VARYINGS) {
            /* was dropped silently, and in[n] below then read past the table */
            tvk_report("tvk: fragment shader refused, more than %u inputs besides the position", TVK_MAX_VARYINGS);
            return -1;
         }
         if (info->in[i].sn == TGSI_SEMANTIC_COLOR)
            prog->bfc[info->in[i].si] = j;
         else if (info->in[i].sn == TGSI_SEMANTIC_PRIMID)
            prog->attrs[2] |= NV50_3D_VP_GP_BUILTIN_ATTR_EN_PRIMITIVE_ID;
         prog->in[j] = (struct tvk_varying) {
            .id = i, .mask = info->in[i].mask, .sn = info->in[i].sn, .si = info->in[i].si,
            .linear = info->in[i].linear,
         };
         prog->in_nr++;
      }
   }
   if (!(prog->interp & (8 << 24))) {
      ++nintp;
      prog->interp |= 8 << 24;
   }
   for (i = 0; i < prog->in_nr; ++i) {
      int j = prog->in[i].id;
      prog->in[i].hw = nintp;
      for (c = 0; c < 4; ++c)
         if (prog->in[i].mask & (1 << c))
            info->in[j].slot[c] = nintp++;
   }
   nflat = (n < m) ? (nintp - prog->in[n].hw) : 0;
   nintp -= tvk_bitcount4(prog->interp >> 24);
   nvary = nintp - nflat;
   prog->interp |= nvary << NV50_3D_FP_INTERPOLANT_CTRL_COUNT_NONFLAT__SHIFT;
   prog->interp |= nintp << NV50_3D_FP_INTERPOLANT_CTRL_COUNT__SHIFT;

   prog->colors = 4 << NV50_3D_SEMANTIC_COLOR_FFC0_ID__SHIFT;
   for (i = 0; i < 2; ++i)
      if (prog->bfc[i] < 0xff)
         prog->colors += tvk_bitcount4(prog->in[prog->bfc[i]].mask) << 16;

   /* numColourResults cuenta variables (un array de salidas es una): se cuentan las salidas de color */
   unsigned ncolor = 0;
   for (i = 0; i < info->numOutputs; ++i)
      ncolor += info->out[i].sn == TGSI_SEMANTIC_COLOR;
   if (MAX2(ncolor, info->prop.fp.numColourResults) > 1)
      prog->fp_flags[0] |= NV50_3D_FP_CONTROL_MULTIPLE_RESULTS;
   for (i = 0; i < info->numOutputs && i < 16; ++i) {
      prog->out[i] = (struct tvk_varying) {
         .id = i, .sn = info->out[i].sn, .si = info->out[i].si, .mask = info->out[i].mask,
      };
      if (i == info->io.fragDepth || i == info->io.sampleMask)
         continue;
      prog->out[i].hw = info->out[i].si * 4;
      for (c = 0; c < 4; ++c)
         info->out[i].slot[c] = prog->out[i].hw + c;
      prog->max_out = MAX2(prog->max_out, prog->out[i].hw + 4);
   }
   if (info->io.sampleMask < 80)
      info->out[info->io.sampleMask].slot[0] = prog->max_out++;
   if (info->io.fragDepth < 80)
      info->out[info->io.fragDepth].slot[2] = prog->max_out++;
   if (!prog->max_out)
      prog->max_out = 4;
   return 0;
}

static int
tvk_assign_slots(struct nv50_ir_prog_info_out *info)
{
   switch (info->type) {
   case MESA_SHADER_VERTEX:
   case MESA_SHADER_GEOMETRY:
      return tvk_vertprog_assign_slots(info);
   case MESA_SHADER_FRAGMENT:
      return tvk_fragprog_assign_slots(info);
   case MESA_SHADER_COMPUTE:
      return 0;
   default:
      return -1;
   }
}

/* ---- Objeto vk_shader ---- */

static unsigned tvk_code_segment(mesa_shader_stage stage);
static bool tvk_code_pending_add(struct tvk_device *dev, uint32_t seg, uint32_t base, uint32_t size);

static void tvk_const_ctx_mark_dead(struct tvk_device *dev, struct tvk_const_ctx *ctx);
static void tvk_const_ctx_release(struct tvk_device *dev, struct tvk_const_ctx *ctx);

static void
tvk_shader_destroy(struct vk_device *vk_dev, struct vk_shader *vk_shader,
                   const VkAllocationCallbacks *pAllocator)
{
   struct tvk_shader *sh = container_of(vk_shader, struct tvk_shader, vk);
   if (sh->const_ctx) {
      struct tvk_device *dev = container_of(vk_dev, struct tvk_device, vk);
      struct tvk_const_ctx *ctx = sh->const_ctx;
      sh->const_ctx = NULL;
      tvk_const_ctx_mark_dead(dev, ctx);
      tvk_const_ctx_release(dev, ctx);
   }
   if (sh->fast)
      tvk_shader_destroy(vk_dev, &sh->fast->vk, pAllocator);
   if (sh->code_in_seg) {
      struct tvk_device *dev = container_of(vk_dev, struct tvk_device, vk);
      unsigned seg = tvk_code_segment(sh->vk.stage);
      simple_mtx_lock(&dev->code_lock);
      bool kept = tvk_code_pending_add(dev, seg, sh->code_base, sh->code_alloc_size);
      simple_mtx_unlock(&dev->code_lock);
      if (!kept)
         tvk_report("shader code space lost: more than %u separate ranges wait for the queue to empty", TVK_CODE_MAX_RANGES);
   }
   free(sh->code);
   free(sh->reloc);
   vk_shader_free(vk_dev, pAllocator, &sh->vk);
}

/* Tamaño de los datos de recolocación del codegen: RelocInfo (4 palabras) + RelocEntry de 20 bytes
 * (data, mask, offset, int8 bitPos, enum type) */
static uint32_t
tvk_reloc_size(const void *reloc)
{
   return reloc ? 16 + ((const uint32_t *)reloc)[3] * 20 : 0;
}

_Static_assert(offsetof(struct tvk_shader, vk) == 0, "vk_shader_zalloc initializes the first field");
#define TVK_SHADER_DATA_OFFSET offsetof(struct tvk_shader, max_gpr)

/* Para la caché: el código final (las correcciones de interpolación no cambian) y su recolocación, que
 * se vuelve a aplicar al cargarlo en otra posición (RelocEntry::apply borra los bits antes) */
static bool
tvk_shader_serialize(struct vk_device *vk_dev, const struct vk_shader *vk_shader,
                     struct blob *blob)
{
   const struct tvk_shader *sh = container_of(vk_shader, struct tvk_shader, vk);
   blob_write_uint32(blob, sh->vk.stage);
   blob_write_uint32(blob, sh->code_size);
   blob_write_bytes(blob, sh->code, sh->code_size);
   blob_write_uint32(blob, sh->reloc_size);
   blob_write_bytes(blob, sh->reloc, sh->reloc_size);
   blob_write_bytes(blob, (const char *)sh + TVK_SHADER_DATA_OFFSET,
                    sizeof(*sh) - TVK_SHADER_DATA_OFFSET);
   blob_write_uint32(blob, sh->fast != NULL);
   return !blob->out_of_memory &&
          (!sh->fast || tvk_shader_serialize(vk_dev, &sh->fast->vk, blob));
}

static const struct vk_shader_ops tvk_shader_ops = {
   .destroy = tvk_shader_destroy,
   .serialize = tvk_shader_serialize,
};

static VkResult tvk_alloc_code(struct tvk_device *dev, struct tvk_shader *sh);
static VkResult tvk_write_code(struct tvk_device *dev, struct tvk_shader *sh);

/* The cache already writes children recursively. At most one extra
 * child of a fast fragment shader, never another stage or deeper. */
static bool
tvk_literal_fs(void)
{
   const char *mode = getenv("TVK_LITERAL_FS");
   return mode && !strcmp(mode, "1");
}

/* TVK_GROUP_TEX=N (2 to 15): a fragment shader starts up to N texture reads before it uses the first result. Our code
 * otherwise uses each result in the next instruction, so a thread waits for its reads one at a time (seen in the
 * listing of our own 16-tap shader, 2026-12-30). The same instructions in another order; off by default. */
static unsigned
tvk_group_tex(void)
{
   const char *mode = getenv("TVK_GROUP_TEX");
   const int n = mode ? atoi(mode) : 0;
   return n < 2 ? 0 : MIN2(n, 15);
}

/* TVK_WIDE_HALF (2026-12-30): a half from a texture read or bound for an output keeps its 32 bits. The translator rounds
 * it to 16 bits and back there as Metal would (fquantize2f16), two instructions a number: 16 of 94 in our own test
 * shader. The arithmetic between already runs unrounded. Results can differ from Metal's in the last bit; off by default. */
static bool
tvk_wide_half(void)
{
   const char *mode = getenv("TVK_WIDE_HALF");
   return mode && !strcmp(mode, "1");
}

static bool
tvk_drop_half_rounding_instr(nir_builder *b, nir_alu_instr *alu, void *count)
{
   if (alu->op != nir_op_fquantize2f16)
      return false;
   b->cursor = nir_before_instr(&alu->instr);
   nir_def_replace(&alu->def, nir_ssa_for_alu_src(b, alu, 0));
   *(unsigned *)count += alu->def.num_components;
   return true;
}

static void
tvk_drop_half_rounding(nir_shader *nir)
{
   unsigned count = 0;
   nir_shader_alu_pass(nir, tvk_drop_half_rounding_instr, nir_metadata_control_flow, &count);
   /* a count only, never code: it says whether a shader had anything to gain */
   if (count)
      fprintf(stderr, "tesla: wide half: %u roundings left out\n", count);
}

uint8_t
tvk_cache_abi(void)
{
   return (tvk_literal_fs() ? 2 | 4 : 2) | (tvk_wide_half() ? 8 : 0) | tvk_group_tex() << 4;
}

struct tvk_waiting { const nir_block *block; bool uses; };

static bool
tvk_src_is_pending(nir_src *src, void *data)
{
   struct tvk_waiting *w = data;
   const nir_instr *from = nir_def_instr(src->ssa);
   w->uses |= from->block == w->block && from->pass_flags;
   return true;
}

static void
tvk_place_held(struct util_dynarray *held, nir_cursor cursor, bool *progress)
{
   util_dynarray_foreach(held, nir_instr *, h) {
      nir_instr_move(cursor, *h);
      cursor = nir_after_instr(*h);
      *progress = true;
   }
   util_dynarray_clear(held);
}

/* Holds back arithmetic on texture results until `limit` reads have started, or until something that is not
 * arithmetic needs a result (a read at a computed place, an output, the end of the block). */
static bool
tvk_group_tex_reads(nir_shader *nir, unsigned limit)
{
   bool progress = false;
   struct util_dynarray held = UTIL_DYNARRAY_INIT;
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         unsigned started = 0;
         nir_foreach_instr_safe(instr, block) {
            instr->pass_flags = 0;
            if (instr->type == nir_instr_type_phi)
               continue;
            struct tvk_waiting w = { block, false };
            nir_foreach_src(instr, tvk_src_is_pending, &w);
            const bool tex = instr->type == nir_instr_type_tex;
            if (!tex && instr->type == nir_instr_type_alu && w.uses) {
               instr->pass_flags = 1;
               util_dynarray_append(&held, instr);
               continue;
            }
            if (w.uses || instr->type == nir_instr_type_jump || (tex && started == limit)) {
               tvk_place_held(&held, nir_before_instr(instr), &progress);
               started = 0;
            }
            if (tex) {
               instr->pass_flags = 1;
               started++;
            }
         }
         tvk_place_held(&held, nir_after_block_before_jump(block), &progress);
      }
      nir_progress(true, impl, nir_metadata_control_flow);
   }
   util_dynarray_fini(&held);
   return progress;
}

/* A cached shader's counts come with the data and index these tables (review 2027-01-01). */
static bool
tvk_counts_fit(const struct tvk_shader *sh)
{
   return sh->constant_count <= TVK_MAX_UBOS && sh->const_site_count <= TVK_MAX_CONST_SITES &&
          sh->ssbo_count <= TVK_MAX_SSBOS && sh->ubo_count <= TVK_MAX_UBOS && sh->tex_count <= TVK_MAX_TEXTURES &&
          sh->smp_count <= TVK_MAX_TEXTURES && sh->img_count <= TVK_MAX_IMAGES &&
          sh->gfx.in_nr <= TVK_MAX_VARYINGS && sh->gfx.out_nr <= TVK_MAX_VARYINGS;
}

static VkResult
tvk_read_shader(struct vk_device *vk_dev, struct blob_reader *blob, unsigned fast,
                const VkAllocationCallbacks *pAllocator, struct vk_shader **shader_out)
{
   struct tvk_device *dev = container_of(vk_dev, struct tvk_device, vk);
   const mesa_shader_stage stage = blob_read_uint32(blob);
   if (blob->overrun || (stage != MESA_SHADER_VERTEX && stage != MESA_SHADER_FRAGMENT &&
                         stage != MESA_SHADER_GEOMETRY && stage != MESA_SHADER_COMPUTE))
      return vk_error(dev, VK_ERROR_INCOMPATIBLE_SHADER_BINARY_EXT);

   struct tvk_shader *sh = vk_shader_zalloc(&dev->vk, &tvk_shader_ops, stage, pAllocator, sizeof(*sh));
   if (!sh)
      return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);
   sh->code_size = blob_read_uint32(blob);
   const void *code = blob_read_bytes(blob, sh->code_size);
   sh->reloc_size = blob_read_uint32(blob);
   const void *reloc = blob_read_bytes(blob, sh->reloc_size);
   blob_copy_bytes(blob, (char *)sh + TVK_SHADER_DATA_OFFSET, sizeof(*sh) - TVK_SHADER_DATA_OFFSET);
   uint32_t extra = blob_read_uint32(blob);
   if (extra > 1 || (extra && stage != MESA_SHADER_VERTEX && stage != MESA_SHADER_FRAGMENT) ||
       (extra && fast && (fast >= 2 || stage != MESA_SHADER_FRAGMENT)) ||
       !!sh->constant_count != !!fast ||
       sh->constant_count + sh->ubo_count > TVK_MAX_UBOS ||
       blob->overrun || !sh->code_size || !tvk_counts_fit(sh) ||
       /* the size is read from the record's first 16 bytes */
       (sh->reloc_size && (sh->reloc_size < 16 || tvk_reloc_size(reloc) != sh->reloc_size))) {
      vk_shader_free(&dev->vk, pAllocator, &sh->vk);
      return vk_error(dev, VK_ERROR_INCOMPATIBLE_SHADER_BINARY_EXT);
   }
   sh->code = malloc(sh->code_size);
   sh->reloc = sh->reloc_size ? malloc(sh->reloc_size) : NULL;
   if (!sh->code || (sh->reloc_size && !sh->reloc)) {
      tvk_shader_destroy(&dev->vk, &sh->vk, pAllocator);
      return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);
   }
   memcpy(sh->code, code, sh->code_size);
   if (sh->reloc_size)
      memcpy(sh->reloc, reloc, sh->reloc_size);
   sh->vk.scratch_size = sh->tls_space;

   VkResult result = tvk_tls_crecer(dev, sh->tls_space);
   if (result == VK_SUCCESS)
      result = tvk_alloc_code(dev, sh);
   if (result != VK_SUCCESS) {
      tvk_shader_destroy(&dev->vk, &sh->vk, pAllocator);
      return result;
   }
   if (sh->reloc)
      nv50_ir_relocate_code(sh->reloc, sh->code, sh->code_base, 0, 0);
   result = tvk_write_code(dev, sh);
   if (result != VK_SUCCESS) {
      tvk_shader_destroy(&dev->vk, &sh->vk, pAllocator);
      return result;
   }
   if (extra) {
      struct vk_shader *child;
      result = tvk_read_shader(vk_dev, blob, fast + 1, pAllocator, &child);
      if (result != VK_SUCCESS || child->stage != stage) {
         if (result == VK_SUCCESS)
            tvk_shader_destroy(vk_dev, child, pAllocator);
         tvk_shader_destroy(vk_dev, &sh->vk, pAllocator);
         return VK_ERROR_INCOMPATIBLE_SHADER_BINARY_EXT;
      }
      if (fast && !tvk_literal_fs()) {
         tvk_shader_destroy(vk_dev, child, pAllocator);
      } else {
         sh->fast = container_of(child, struct tvk_shader, vk);
         sh->vk.scratch_size = MAX2(sh->vk.scratch_size, child->scratch_size);
      }
   }
   if (getenv("TVK_DEBUG_CACHE"))
      fprintf(stderr, "tesla: shader %s de la caché (%u bytes en 0x%x)\n", mesa_shader_stage_name(stage),
              sh->code_size, sh->code_base);
   if (!fast)
      tvk_watch_facts(&sh->vk);
   *shader_out = &sh->vk;
   return VK_SUCCESS;
}

static unsigned
tvk_code_segment(mesa_shader_stage stage)
{
   return stage == MESA_SHADER_VERTEX ? TVK_CODE_SEG_VP :
          stage == MESA_SHADER_GEOMETRY ? TVK_CODE_SEG_GP : TVK_CODE_SEG_FP;
}

static VkResult
tvk_deserialize(struct vk_device *dev, struct blob_reader *blob, uint32_t binary_version,
                const VkAllocationCallbacks *allocator, struct vk_shader **out)
{
   return tvk_read_shader(dev, blob, false, allocator, out);
}

/* ---- Reparto de los segmentos de codigo ----
 * Cada shader reserva su sitio al crearse (tvk_alloc_code) y lo devuelve al
 * destruirse, pero el chip puede estar ejecutandolo todavia: el rango va a
 * la lista de pendientes y solo pasa a la de libres cuando la cola esta
 * vacia (tvk_device_wait_idle), nunca antes. Si una lista se llena, el
 * rango se pierde, que es el comportamiento de antes. */

/* Mete [base, base+size) en la lista ordenada, juntando vecinos. */
static bool
tvk_code_range_add(struct tvk_code_range *list, uint32_t *count,
                   uint32_t base, uint32_t size)
{
   uint32_t n = *count, i = 0;
   while (i < n && list[i].base + list[i].size < base)
      i++;
   while (i < n && list[i].base <= base + size) {
      uint32_t end = base + size;
      if (list[i].base + list[i].size > end)
         end = list[i].base + list[i].size;
      if (list[i].base < base)
         base = list[i].base;
      size = end - base;
      memmove(&list[i], &list[i + 1], (n - i - 1) * sizeof(*list));
      n--;
   }
   if (i > 0 && list[i - 1].base + list[i - 1].size >= base) {
      uint32_t end = base + size;
      if (list[i - 1].base + list[i - 1].size > end)
         end = list[i - 1].base + list[i - 1].size;
      list[i - 1].size = end - list[i - 1].base;
      *count = n;
      return true;
   }
   if (n >= TVK_CODE_MAX_RANGES)
      return false;
   memmove(&list[i + 1], &list[i], (n - i) * sizeof(*list));
   list[i].base = base;
   list[i].size = size;
   *count = n + 1;
   return true;
}

/* Saca el primer hueco donde quepa size (first-fit). */
static bool
tvk_code_range_take(struct tvk_code_range *list, uint32_t *count,
                    uint32_t size, uint32_t *base_out)
{
   uint32_t n = *count;
   for (uint32_t i = 0; i < n; i++) {
      if (list[i].size < size)
         continue;
      *base_out = list[i].base;
      if (list[i].size == size) {
         memmove(&list[i], &list[i + 1], (n - i - 1) * sizeof(*list));
         *count = n - 1;
      } else {
         list[i].base += size;
         list[i].size -= size;
      }
      return true;
   }
   return false;
}

/* Con code_lock: primero un hueco libre, luego el final del segmento. */
static bool
tvk_code_take_locked(struct tvk_device *dev, unsigned seg, uint32_t size,
                     uint32_t *base_out)
{
   if (tvk_code_range_take(dev->code_free[seg], &dev->code_free_count[seg],
                           size, base_out))
      return true;
   if (dev->code_used[seg] + size <= TVK_CODE_SEG_SIZE(seg)) {
      *base_out = dev->code_used[seg];
      dev->code_used[seg] += size;
      return true;
   }
   return false;
}

/* Con code_lock: los pendientes ya son seguros y pasan a libres. */
static void
tvk_code_flush_pending(struct tvk_device *dev)
{
   for (uint32_t i = 0; i < dev->code_pending_count; i++) {
      struct tvk_code_pending *pend = &dev->code_pending[i];
      tvk_code_range_add(dev->code_free[pend->seg],
                         &dev->code_free_count[pend->seg],
                         pend->base, pend->size);
   }
   dev->code_pending_count = 0;
}

/* With code_lock: a destroyed shader's range waits here. Neighbours in the same segment become one entry, so a
 * program that destroys many shaders at once (their ranges lie side by side) does not fill the list. Before this
 * every range took an entry, and the 65th and later ones were lost for good without a word (review 2027-01-01).
 * False: the list is full of ranges that do not touch, and this one is lost. */
static bool
tvk_code_pending_add(struct tvk_device *dev, uint32_t seg, uint32_t base, uint32_t size)
{
   for (uint32_t i = 0; i < dev->code_pending_count; i++) {
      struct tvk_code_pending *pend = &dev->code_pending[i];
      if (pend->seg != seg || (pend->base + pend->size != base && base + size != pend->base))
         continue;
      if (base < pend->base)
         pend->base = base;
      pend->size += size;
      /* the grown entry may now touch another one: join those too */
      for (uint32_t j = 0; j < dev->code_pending_count; j++) {
         struct tvk_code_pending *other = &dev->code_pending[j];
         if (j == i || other->seg != seg ||
             (other->base + other->size != pend->base && pend->base + pend->size != other->base))
            continue;
         if (other->base < pend->base)
            pend->base = other->base;
         pend->size += other->size;
         *other = dev->code_pending[--dev->code_pending_count];
         break;
      }
      return true;
   }
   if (dev->code_pending_count >= TVK_CODE_MAX_RANGES)
      return false;
   dev->code_pending[dev->code_pending_count++] = (struct tvk_code_pending) { seg, base, size };
   return true;
}

/* Compute shares the fragment program segment. */
static VkResult
tvk_alloc_code(struct tvk_device *dev, struct tvk_shader *sh)
{
   unsigned seg = tvk_code_segment(sh->vk.stage);
   uint32_t size = align(sh->code_size, 0x40);
   uint32_t base = 0;

   simple_mtx_lock(&dev->code_lock);
   bool ok = tvk_code_take_locked(dev, seg, size, &base);
   simple_mtx_unlock(&dev->code_lock);
   if (!ok && dev->code_pending_count && !tvk_device_wait_idle(dev)) {
      /* La cola esta vacia: ningun pendiente se esta ejecutando ya. */
      simple_mtx_lock(&dev->code_lock);
      tvk_code_flush_pending(dev);
      ok = tvk_code_take_locked(dev, seg, size, &base);
      simple_mtx_unlock(&dev->code_lock);
   }
   if (!ok)
      return vk_errorf(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY, "sin sitio para el código de shaders");
   sh->code_base = base;
   sh->code_alloc_size = size;
   sh->code_in_seg = true;
   return VK_SUCCESS;
}

/* Copia el código (ya recolocado) por la BAR */
static VkResult
tvk_write_code(struct tvk_device *dev, struct tvk_shader *sh)
{
   unsigned seg = tvk_code_segment(sh->vk.stage);
   /* Keep one mapping for all shader writes until the next submit.
    * Serializing with tvk_device_run prevents unmap during a copy. */
   simple_mtx_lock(&dev->code_lock);
   if (!dev->code.map && tvk_bo_map(dev->fd, &dev->code)) {
      simple_mtx_unlock(&dev->code_lock);
      return vk_error(dev, VK_ERROR_MEMORY_MAP_FAILED);
   }
   char *dst = (char *)dev->code.map + TVK_CODE_SEG_BASE(seg) + sh->code_base;
   memcpy(dst, sh->code, sh->code_size);
   __sync_synchronize();
   simple_mtx_unlock(&dev->code_lock);
   return VK_SUCCESS;
}

/* A slow or failed compile, where a program without a terminal can still show it. */
void
tvk_report(const char *format, ...)
{
   va_list args;
   va_start(args, format);
#ifdef __APPLE__
   char line[256];
   vsnprintf(line, sizeof(line), format, args);
   syslog(LOG_NOTICE, "%s", line);
#else
   vfprintf(stderr, format, args);
   fputc('\n', stderr);
#endif
   va_end(args);
}

/* One line per pipeline stage, on a fresh compile and on a cache hit alike. The layer prints it with its job
 * number, which ties it to the pipeline label. Code bytes tie it to the draw line below. Counts only. */
static void
tvk_watch_facts(const struct vk_shader *vk)
{
   if (!tvk_watch)
      return;
   const struct tvk_shader *sh = container_of(vk, struct tvk_shader, vk);
   char line[192];
   snprintf(line, sizeof line, "code %u regs %u tex %u fast-code %u fast-regs %u slots %u "
            "instrs %u fetches %u loops %u fast-instrs %u fast-fetches %u fast-loops %u", sh->code_size,
            sh->max_gpr, sh->tex_count, sh->fast ? sh->fast->code_size : 0, sh->fast ? sh->fast->max_gpr : 0,
            sh->fast ? sh->fast->constant_count : 0, sh->instrs, sh->fetches, sh->loops,
            sh->fast ? sh->fast->instrs : 0, sh->fast ? sh->fast->fetches : 0, sh->fast ? sh->fast->loops : 0);
   tvk_watch(line, vk->stage);
}

void
tvk_watch_draw(const struct tvk_shader *sh, int missing)
{
   const uint8_t bit = missing == -2 ? 4 : missing < 0 ? 1 : 2;
   if (!tvk_watching || (sh->watched & bit))
      return;
   ((struct tvk_shader *)sh)->watched |= bit;   /* a lost race only repeats the line */
   if (missing == -2)
      tvk_report("tvk: draw code %u literal %u regs %u slots %u", sh->code_size,
                 sh->fast->fast->code_size, sh->fast->fast->max_gpr, sh->fast->fast->constant_count);
   else if (missing < 0)
      tvk_report("tvk: draw code %u fast, fast-code %u", sh->code_size, sh->fast->code_size);
   else
      tvk_report("tvk: draw code %u slow, no address for slot %d (push %u field %u)", sh->code_size, missing,
                 sh->fast->constants[missing].push, sh->fast->constants[missing].field);
}

/* Size of a shader at each stage of our own lowering, to see which step makes it grow. Counts only. */
struct tvk_size { unsigned blocks, instrs, tex, loops; };
extern void (*tvk_codegen_log)(const char *format, ...);

static struct tvk_size
tvk_measure(nir_shader *nir)
{
   struct tvk_size n = { 0 };
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         n.blocks++;
         if (block->cf_node.parent->type == nir_cf_node_loop && !nir_cf_node_prev(&block->cf_node))
            n.loops++;
         nir_foreach_instr(instr, block) {
            n.instrs++;
            n.tex += instr->type == nir_instr_type_tex;
         }
      }
   }
   return n;
}

/* Válvula de tamaño: el coste de generar código crece más que linealmente con el nº de
 * instrucciones NIR ya bajadas (medido: ver el informe de la pieza). Por encima de
 * TVK_MAX_INSTRS_OK la variante rápida se salta;
 * por encima de TVK_MAX_INSTRS_ERROR se devuelve un error limpio en tiempo acotado en vez de
 * dejar la aplicación colgada dentro del compilador. TVK_BIG=1 lo apaga (depuración). */
#define TVK_MAX_INSTRS_OK    10000
#define TVK_MAX_INSTRS_ERROR 40000

static bool
tvk_valve_disabled(void)
{
   const char *e = getenv("TVK_BIG");
   return e && *e == '1';
}

static VkResult
tvk_compile_variant(struct tvk_device *dev, struct vk_shader_compile_info *info, unsigned fast,
                   const struct vk_graphics_pipeline_state *state,
                   const VkAllocationCallbacks *pAllocator, struct vk_shader **out)
{
   struct tvk_physical_device *pdev = tvk_device_physical(dev);
   nir_shader *nir = info->nir;
   mesa_shader_stage stage = nir->info.stage;

   if (stage != MESA_SHADER_COMPUTE && stage != MESA_SHADER_VERTEX &&
       stage != MESA_SHADER_GEOMETRY && stage != MESA_SHADER_FRAGMENT) {
      ralloc_free(nir);
      return vk_errorf(dev, VK_ERROR_FEATURE_NOT_PRESENT, "etapa de shader no admitida");
   }

   struct tvk_shader *sh = vk_shader_zalloc(&dev->vk, &tvk_shader_ops, stage,
                                            pAllocator, sizeof(*sh));
   if (!sh) {
      ralloc_free(nir);
      return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);
   }

   if (stage == MESA_SHADER_FRAGMENT) {
      /* muestras: leer gl_SampleID/gl_SamplePosition o interpolar con «sample» obliga a ir por muestra */
      if (BITSET_TEST(nir->info.system_values_read, SYSTEM_VALUE_SAMPLE_ID) ||
          BITSET_TEST(nir->info.system_values_read, SYSTEM_VALUE_SAMPLE_POS) ||
          nir->info.fs.uses_sample_qualifier || nir->info.fs.uses_sample_shading)
         sh->gfx.fp_ms |= TVK_FP_PER_SAMPLE;
      if (nir->info.outputs_written & BITFIELD64_BIT(FRAG_RESULT_SAMPLE_MASK))
         sh->gfx.fp_ms |= TVK_FP_SAMPLE_MASK;
      sh->gfx.min_sample_shading = tvk_min_sample_shading(state);
   }

   struct tvk_slot_map map;
   const bool global = tvk_usa_global(nir);
   const bool global_tex = stage != MESA_SHADER_COMPUTE || tvk_global_only_read(nir);
   tvk_build_slots(sh, &map, info->set_layout_count, info->set_layouts, global, global_tex);
   map.sh = sh;
   /* g[15] is reserved for the code generator's memory barrier. */
   if (stage == MESA_SHADER_COMPUTE &&
       (map.overflow || sh->ssbo_count + sh->img_count > TVK_MAX_SSBOS ||
        (global && map.global < 0))) {
      ralloc_free(nir);
      vk_shader_free(&dev->vk, pAllocator, &sh->vk);
      return vk_errorf(dev, VK_ERROR_FEATURE_NOT_PRESENT, "compute descriptor slots exhausted");
   }
   /* con nullDescriptor se acota siempre: un descriptor nulo tiene tamaño 0 y su ranura no lleva a ninguna memoria */
   const bool nulos = dev->vk.enabled_features.nullDescriptor;
   const struct tvk_size first = tvk_measure(nir);
   tvk_lower_nir(nir, &map, nulos || (info->robustness &&
                 info->robustness->storage_buffers != VK_PIPELINE_ROBUSTNESS_BUFFER_BEHAVIOR_DISABLED_EXT),
                 nulos || (info->robustness &&
                 info->robustness->images != VK_PIPELINE_ROBUSTNESS_IMAGE_BEHAVIOR_DISABLED_EXT), fast);
   if (fast && !sh->constant_count) {
      ralloc_free(nir);
      vk_shader_free(&dev->vk, pAllocator, &sh->vk);
      return VK_ERROR_FEATURE_NOT_PRESENT;
   }

   if (stage == MESA_SHADER_COMPUTE) {
      const uint32_t x = nir->info.workgroup_size[0], y = nir->info.workgroup_size[1],
                     z = nir->info.workgroup_size[2];
      if (!x || !y || !z || x > 512 || y > 512 || z > 64 || x * y * z > 512 ||
          nir->info.shared_size > 16384 - TVK_SHARED_BASE) {
         ralloc_free(nir);
         vk_shader_free(&dev->vk, pAllocator, &sh->vk);
         return vk_errorf(dev, VK_ERROR_FEATURE_NOT_PRESENT, "compute block or shared memory exceeds NV50 limits");
      }
      sh->block[0] = nir->info.workgroup_size[0];
      sh->block[1] = nir->info.workgroup_size[1];
      sh->block[2] = nir->info.workgroup_size[2];
   }

   /* valores «sin usar» como nv50_program_translate */
   const uint8_t undef = stage == MESA_SHADER_VERTEX ? 0x40 : 0x80;
   sh->gfx.bfc[0] = sh->gfx.bfc[1] = 0xff;
   sh->gfx.clpd[0] = sh->gfx.clpd[1] = undef;
   sh->gfx.psiz = undef;

   struct nv50_ir_prog_info pi = {0};
   struct nv50_ir_prog_info_out po = {0};
   pi.type = stage;
   pi.target = pdev->chipset;
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, tvk_lower_final_instr, nir_metadata_control_flow, NULL);
   if (stage == MESA_SHADER_FRAGMENT && tvk_wide_half())
      tvk_drop_half_rounding(nir);
   if (stage == MESA_SHADER_FRAGMENT && tvk_group_tex())
      tvk_group_tex_reads(nir, tvk_group_tex());
   pi.bin.nir = nir;
   pi.bin.smemSize = stage == MESA_SHADER_COMPUTE ? nir->info.shared_size + TVK_SHARED_BASE : 0;
   /* con memoria global (direcciones de buffer) alguna pasada del nivel 1 del codegen estropea los accesos (datos en
    * el registro de dirección, escrituras perdidas): sin optimizar van bien. TVK_OPT: para depurar el codegen.
    * Only compute that writes by address has those accesses: other shaders read global memory through a texture
    * (tvk_lower_global_instr), so they keep the optimizer. Without it one of WindowServer's
    * shaders took 38 s and then failed to compile (2026-12-28). */
   pi.optLevel = getenv("TVK_OPT") ? atoi(getenv("TVK_OPT")) : global && !global_tex && !getenv("TVK_GOPT") ? 0 : 3;
   pi.dbgFlags = (getenv("TVK_DEBUG_SHADER") ? NV50_IR_DEBUG_BASIC : 0);
   pi.io.auxCBSlot = 15;
   pi.io.bufInfoBase = TVK_CB_AUX_BUF_INFO(0);
   pi.io.membarOffset = TVK_CB_AUX_MEMBAR_OFFSET;
   pi.io.gmemMembar = 15;
   pi.io.msInfoCBSlot = 15;
   pi.io.msInfoBase = TVK_CB_AUX_MS_OFFSET;
   pi.io.sampleInfoBase = TVK_CB_AUX_SAMPLE_OFFSET;
   pi.io.suInfoBase = TVK_CB_AUX_TEX_MS_OFFSET;
   pi.io.ucpBase = 0;
   pi.io.genUserClip = 0;
   pi.assignSlots = tvk_assign_slots;
   if (stage == MESA_SHADER_COMPUTE)
      pi.prop.cp.inputOffset = 0x14;
   po.driverPriv = &sh->gfx;

   if (getenv("TVK_DEBUG_SHADER")) {
      fprintf(stderr, "tesla: %u direct constant slots\n", sh->constant_count);
      nir_print_shader(nir, stderr);
   }

   /* las salidas de XFB: se miran después de compilar (hacen falta los registros) */
   nir_xfb_info *xfb = NULL;
   if ((stage == MESA_SHADER_VERTEX || stage == MESA_SHADER_GEOMETRY) && nir->xfb_info) {
      const size_t xfb_size = nir_xfb_info_size(nir->xfb_info->output_count);
      if ((xfb = malloc(xfb_size)))
         memcpy(xfb, nir->xfb_info, xfb_size);
   }

   unsigned instrs = 0;
   nir_foreach_function_impl(impl, nir)
      nir_foreach_block(block, impl)
         instrs += exec_list_length(&block->instr_list);
   const struct tvk_size last = tvk_measure(nir);
   sh->instrs = last.instrs;
   sh->fetches = last.tex;   /* pictures sampled, plus buffer reads that go through a texture unit */
   sh->loops = last.loops;
   if (!tvk_valve_disabled() && last.instrs > TVK_MAX_INSTRS_ERROR) {
      ralloc_free(nir);
      free(xfb);
      vk_shader_free(&dev->vk, pAllocator, &sh->vk);
      return vk_errorf(dev, VK_ERROR_UNKNOWN,
                       "shader demasiado grande: %u instrucciones NIR (máximo %u)",
                       last.instrs, (unsigned)TVK_MAX_INSTRS_ERROR);
   }
   if (tvk_watch) {
      /* Log before entering the compiler. The ordinary timing log needs it to return. */
      char phase[128];
      snprintf(phase, sizeof phase, "nv50%s %u instructions %u blocks %u loops, before lowering %u %u %u tex %u to %u",
               fast ? "-fast" : "", instrs, last.blocks, last.loops, first.instrs, first.blocks, first.loops,
               first.tex, last.tex);
      tvk_watch(phase, stage);
   }
   tvk_codegen_log = tvk_report;
   const int64_t before = os_time_get_nano();
   int ret = nv50_ir_generate_code(&pi, &po);
   const int64_t took = (os_time_get_nano() - before) / 1000000;
   if (tvk_watch) tvk_watch("release-nir", stage);
   ralloc_free(nir);
   if (tvk_watch) tvk_watch("upload", stage);
   if (ret || took > 200)
      tvk_report("tvk: %s shader, %u instructions, optimizer %d: %lld ms, result %d, %u bytes, %u registers, %u spill",
                 mesa_shader_stage_name(stage), instrs, pi.optLevel, (long long)took, ret,
                 ret ? 0 : po.bin.codeSize, po.bin.maxGPR + 1, po.bin.tlsSpace);
   if (ret || took > 200)
      tvk_report("tvk: buffer reads %u, words %u, aligned to 16 %u, in loops %u",
                 tvk_loads.n, tvk_loads.words, tvk_loads.aligned, tvk_loads.looped);
   if (ret || took > 200)
      tvk_report("tvk: size before lowering %u blocks %u instructions %u textures %u loops, after %u %u %u %u",
                 first.blocks, first.instrs, first.tex, first.loops, last.blocks, last.instrs, last.tex, last.loops);
   if (!ret)
      tvk_xfb_state(&sh->gfx, xfb, &po);
   free(xfb);
   if (ret) {
      vk_shader_free(&dev->vk, pAllocator, &sh->vk);
      return vk_errorf(dev, VK_ERROR_UNKNOWN, "el compilador nv50 falló (%d)", ret);
   }

   sh->code = po.bin.code;
   sh->code_size = po.bin.codeSize;
   sh->max_gpr = MAX2(4, (po.bin.maxGPR >> 1) + 1);
   sh->tls_space = po.bin.tlsSpace;
   sh->smem_size = po.bin.smemSize;
   sh->num_barriers = po.numBarriers;
   sh->vk.scratch_size = po.bin.tlsSpace;
   if (stage == MESA_SHADER_COMPUTE && getenv("TVK_CHECK_FIELDS"))
      fprintf(stderr, "tvk size: %ux%ux%u, %u bytes, %u registers (highest half %u), %u spill, %u shared, %u buffers %u pictures %u textures\n",
              sh->block[0], sh->block[1], sh->block[2], sh->code_size, sh->max_gpr, po.bin.maxGPR, sh->tls_space, sh->smem_size,
              sh->ssbo_count, sh->img_count, sh->tex_count);

   sh->gfx.clip_enable = (1 << po.io.clipDistances) - 1;
   sh->gfx.cull_enable = ((1 << po.io.cullDistances) - 1) << po.io.clipDistances;
   for (unsigned i = 0; i < po.io.cullDistances; ++i)
      sh->gfx.clip_mode |= 1u << ((po.io.clipDistances + i) * 4);
   if (stage == MESA_SHADER_FRAGMENT) {
      if (po.prop.fp.writesDepth) {
         sh->gfx.fp_flags[0] |= NV50_3D_FP_CONTROL_EXPORTS_Z;
         sh->gfx.fp_flags[1] = 0x11;
      }
      if (po.prop.fp.usesDiscard)
         sh->gfx.fp_flags[0] |= NV50_3D_FP_CONTROL_USES_KIL;
   } else if (stage == MESA_SHADER_GEOMETRY) {
      sh->gfx.gp_prim = po.prop.gp.outputPrim == MESA_PRIM_LINE_STRIP ? NV50_3D_GP_OUTPUT_PRIMITIVE_TYPE_LINE_STRIP :
                        po.prop.gp.outputPrim == MESA_PRIM_TRIANGLE_STRIP ?
                        NV50_3D_GP_OUTPUT_PRIMITIVE_TYPE_TRIANGLE_STRIP : NV50_3D_GP_OUTPUT_PRIMITIVE_TYPE_POINTS;
      sh->gfx.gp_vert_count = CLAMP(po.prop.gp.maxVertices, 1, 1024);
   }

   VkResult result = tvk_tls_crecer(dev, sh->tls_space);
   if (result == VK_SUCCESS)
      result = tvk_alloc_code(dev, sh);
   if (result == VK_SUCCESS) {
      /* saltos absolutos: se recolocan a la posición final; con minSampleShading las entradas se interpolan en la
       * muestra (force_persample_interp de nv50; tvk_lower_interp_at_instr lo tiene en cuenta) */
      if (po.bin.relocData)
         nv50_ir_relocate_code(po.bin.relocData, sh->code, sh->code_base, 0, 0);
      if (po.bin.fixupData)
         nv50_ir_apply_fixups(po.bin.fixupData, sh->code, stage == MESA_SHADER_FRAGMENT && sh->gfx.min_sample_shading > 0.0f,
                              false, 0xff, false);
      result = tvk_write_code(dev, sh);
   }
   /* la recolocación se guarda para la caché */
   sh->reloc = po.bin.relocData;
   sh->reloc_size = tvk_reloc_size(po.bin.relocData);
   free(po.bin.fixupData);
   if (result != VK_SUCCESS) {
      tvk_shader_destroy(&dev->vk, &sh->vk, pAllocator);
      return result;
   }

   if (getenv("TVK_DEBUG_SHADER"))
      fprintf(stderr, "tesla: shader %s %u bytes en 0x%x, %u GPR, %u salidas, %u B compartida, "
              "%u B local, ssbo %u, ubo %u, tex %u\n", mesa_shader_stage_name(stage),
              sh->code_size, sh->code_base, sh->max_gpr, sh->gfx.max_out, sh->smem_size,
              sh->tls_space, sh->ssbo_count, sh->ubo_count, sh->tex_count);
   if (getenv("TVK_DEBUG_SHADER") && stage != MESA_SHADER_COMPUTE) {
      for (unsigned i = 0; i < sh->gfx.in_nr; i++)
         fprintf(stderr, "tesla:   in[%u] id %u sn %u si %u mask %x hw %u\n", i, sh->gfx.in[i].id, sh->gfx.in[i].sn,
                 sh->gfx.in[i].si, sh->gfx.in[i].mask, sh->gfx.in[i].hw);
      for (unsigned i = 0; i < sh->gfx.out_nr; i++)
         fprintf(stderr, "tesla:   out[%u] id %u sn %u si %u mask %x hw %u\n", i, sh->gfx.out[i].id,
                 sh->gfx.out[i].sn, sh->gfx.out[i].si, sh->gfx.out[i].mask, sh->gfx.out[i].hw);
   }

   *out = &sh->vk;
   if (tvk_watch) tvk_watch("runtime-cache", stage);
   return VK_SUCCESS;
}

/* ---- Constant texture/sampler index variants (TVK_CONST_INDEX) ----
 *
 * Round 3 measured the cost of a runtime texture index: when the index
 * into a texture/sampler array is not a NIR constant, tvk_cadena builds
 * one access per array element and the chip picks per pixel (+40 dynamic
 * instructions per pixel and 13.5x the code size on the login blur,
 * versus a constant index, which collapses to the plain-copy kernel).
 * WindowServer's blur supplies the index as data: it is constant for a
 * whole draw but differs between draws, so it cannot fold at pipeline
 * creation. This block bakes it instead:
 *
 * - At pipeline creation (only with TVK_CONST_INDEX=1) the pristine NIR
 *   is cloned and scanned. A "site" is a dynamic texture/sampler array
 *   index whose SSA value traces in a straight line (adds/subtracts of
 *   constants, movs, width-preserving casts) to ONE load of a 32-bit
 *   word from the push constants or from a UBO field at a constant byte
 *   offset. Anything else (per-pixel values, phis, buffer/global loads,
 *   non-constant offsets) is not a site and keeps today's shader.
 * - At draw time the words are read (see tvk_const_fetch_word for the
 *   finality argument) and form the variant key. A hit uses the baked
 *   variant; a miss uses the plain shader and queues ONE background
 *   compile. No draw ever compiles or waits. At most
 *   TVK_MAX_CONST_VARIANTS variants per shader, no eviction.
 * - tvk_const_index_bake re-runs the finder on a fresh clone of the
 *   template and refuses unless it reproduces the recorded sites
 *   exactly, then replaces each site's index def with the constant.
 *   The ordinary pre-lowering fold then collapses the selection tree.
 */

static VkResult tvk_compile_shader(struct tvk_device *dev,
                                   struct vk_shader_compile_info *info,
                                   const struct vk_graphics_pipeline_state *state,
                                   const VkAllocationCallbacks *allocator,
                                   struct vk_shader **out);

struct tvk_ci_found {
   struct tvk_const_site site;
   nir_def *index_def;            /* the SSA value used as the array index */
   nir_intrinsic_instr *root;     /* the load the value comes from */
};

static bool
tvk_const_index_on(void)
{
   const char *e = getenv("TVK_CONST_INDEX");
   return e && !strcmp(e, "1");
}

/* Constant byte offset of a load_deref, walking the deref chain from the
 * variable down. Only var/struct/constant-array steps over types with
 * explicit layout are accepted; anything dynamic returns -1. */
static int64_t
tvk_ci_deref_offset(nir_deref_instr *deref)
{
   nir_deref_instr *chain[16];
   unsigned n = 0;
   for (nir_deref_instr *d = deref; d; d = nir_deref_instr_parent(d)) {
      if (n >= ARRAY_SIZE(chain))
         return -1;
      chain[n++] = d;
      if (d->deref_type == nir_deref_type_var)
         break;
   }
   if (!n || chain[n - 1]->deref_type != nir_deref_type_var)
      return -1;
   int64_t off = 0;
   for (int i = (int)n - 2; i >= 0; i--) {
      nir_deref_instr *d = chain[i];
      const struct glsl_type *parent_type = chain[i + 1]->type;
      if (d->deref_type == nir_deref_type_struct) {
         int o = glsl_get_struct_field_offset(parent_type, d->strct.index);
         if (o < 0)
            return -1;
         off += o;
      } else if (d->deref_type == nir_deref_type_array) {
         if (!nir_src_is_const(d->arr.index))
            return -1;
         unsigned stride = glsl_get_explicit_stride(parent_type);
         if (!stride)
            return -1;
         off += (int64_t)stride * (int64_t)nir_src_as_uint(d->arr.index);
      } else {
         return -1;
      }
   }
   return off;
}

/* Classify a root load. On success fills kind/set/binding/offset of the
 * site (delta and len are the caller's) and returns true. */
static bool
tvk_ci_root(nir_intrinsic_instr *load, struct tvk_const_site *site)
{
   if (load->intrinsic == nir_intrinsic_load_deref) {
      nir_deref_instr *deref = nir_src_as_deref(load->src[0]);
      if (!deref)
         return false;
      nir_variable *var = nir_deref_instr_get_variable(deref);
      if (!var)
         return false;
      int64_t off = tvk_ci_deref_offset(deref);
      if (off < 0)
         return false;
      if (var->data.mode == nir_var_mem_push_const) {
         site->kind = TVK_CONST_SITE_PUSH;
         site->set = 0;
         site->binding = 0;
      } else if (var->data.mode == nir_var_mem_ubo) {
         site->kind = TVK_CONST_SITE_UBO;
         site->set = var->data.descriptor_set;
         site->binding = var->data.binding;
      } else {
         return false;
      }
      site->offset = (uint32_t)off;
      return true;
   }
   if (load->intrinsic == nir_intrinsic_load_push_constant) {
      if (!nir_src_is_const(load->src[0]))
         return false;
      site->kind = TVK_CONST_SITE_PUSH;
      site->set = 0;
      site->binding = 0;
      site->offset = nir_intrinsic_base(load) + nir_src_as_uint(load->src[0]);
      return true;
   }
   return false;
}

/* Trace an array-index value back to its root load. Only a straight line
 * of constant adds/subtracts and movs over one 32-bit load is a site. */
static bool
tvk_ci_trace(nir_def *def, struct tvk_ci_found *out)
{
   int64_t delta = 0;
   nir_scalar s = nir_scalar_chase_movs(nir_get_scalar(def, 0));
   for (unsigned step = 0; step < 24; step++) {
      if (nir_scalar_is_intrinsic(s)) {
         nir_intrinsic_instr *load = nir_scalar_as_intrinsic(s);
         if (load->def.bit_size != 32 || s.comp >= load->def.num_components)
            return false;
         if (!tvk_ci_root(load, &out->site))
            return false;
         out->site.offset += 4 * s.comp;
         out->site.delta = (int32_t)delta;
         out->root = load;
         out->index_def = def;
         return true;
      }
      if (!nir_scalar_is_alu(s))
         return false;
      nir_op op = nir_scalar_as_alu(s)->op;
      if (op == nir_op_iadd) {
         nir_scalar x = nir_scalar_chase_alu_src(s, 0);
         nir_scalar y = nir_scalar_chase_alu_src(s, 1);
         bool xc = nir_scalar_is_const(x), yc = nir_scalar_is_const(y);
         if (xc == yc)
            return false;
         delta += (int64_t)(int32_t)nir_scalar_as_uint(xc ? x : y);
         s = nir_scalar_chase_movs(xc ? y : x);
      } else if (op == nir_op_isub) {
         nir_scalar x = nir_scalar_chase_alu_src(s, 0);
         nir_scalar y = nir_scalar_chase_alu_src(s, 1);
         if (nir_scalar_is_const(x) || !nir_scalar_is_const(y))
            return false;
         delta -= (int64_t)(int32_t)nir_scalar_as_uint(y);
         s = nir_scalar_chase_movs(x);
      } else {
         return false;
      }
   }
   return false;
}

static unsigned
tvk_ci_find_full(nir_shader *nir, struct tvk_ci_found *found)
{
   unsigned n = 0;
   nir_function_impl *impl = nir_shader_get_entrypoint(nir);
   if (!impl)
      return 0;
   nir_foreach_block(block, impl) {
      nir_foreach_instr(instr, block) {
         if (instr->type != nir_instr_type_tex)
            continue;
         nir_tex_instr *tex = nir_instr_as_tex(instr);
         for (unsigned si = 0; si < tex->num_srcs; si++) {
            if (tex->src[si].src_type != nir_tex_src_texture_deref &&
                tex->src[si].src_type != nir_tex_src_sampler_deref)
               continue;
            nir_deref_instr *deref = nir_src_as_deref(tex->src[si].src);
            if (!deref || deref->deref_type != nir_deref_type_array)
               continue;
            if (nir_src_is_const(deref->arr.index))
               continue;
            nir_deref_instr *parent = nir_deref_instr_parent(deref);
            const struct glsl_type *at = parent ? parent->type : NULL;
            unsigned len = at && glsl_type_is_array(at) ? glsl_get_length(at) : 0;
            if (!len)
               continue;
            struct tvk_ci_found f;
            memset(&f, 0, sizeof(f));
            if (!tvk_ci_trace(deref->arr.index.ssa, &f)) {
               /* Which kind of value picks the texture? Kinds and numbers only. Said a few times per program. */
               static unsigned said;
               if (tvk_watch && __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 40) {
                  nir_instr *from = nir_def_instr(deref->arr.index.ssa);
                  tvk_report("tvk: texture index not constant: instruction type %u, %s, array %u, stage %u", from->type,
                             from->type == nir_instr_type_alu ? nir_op_infos[nir_instr_as_alu(from)->op].name :
                             from->type == nir_instr_type_intrinsic ?
                                nir_intrinsic_infos[nir_instr_as_intrinsic(from)->intrinsic].name : "-",
                             len, nir->info.stage);
               }
               continue;
            }
            f.site.len = len;
            unsigned j = 0;
            for (; j < n; j++) {
               if (found[j].index_def == f.index_def) {
                  found[j].site.len = MIN2(found[j].site.len, len);
                  break;
               }
            }
            if (j == n && n < TVK_MAX_CONST_SITES)
               found[n++] = f;
         }
      }
   }
   return n;
}

unsigned
tvk_const_index_find(nir_shader *nir, struct tvk_const_site *sites)
{
   struct tvk_ci_found found[TVK_MAX_CONST_SITES];
   unsigned n = tvk_ci_find_full(nir, found);
   for (unsigned i = 0; i < n; i++)
      sites[i] = found[i].site;
   return n;
}

/* Replace every site's index def with the baked constant (word + delta).
 * Refuses unless the finder reproduces the recorded sites exactly on
 * this shader and every value is in range. */
bool
tvk_const_index_bake(nir_shader *nir, const struct tvk_const_site *sites,
                     unsigned count, const uint32_t *words)
{
   struct tvk_ci_found found[TVK_MAX_CONST_SITES];
   unsigned n = tvk_ci_find_full(nir, found);
   if (n != count)
      return false;
   uint32_t values[TVK_MAX_CONST_SITES];
   for (unsigned i = 0; i < n; i++) {
      const struct tvk_const_site *a = &found[i].site, *b = &sites[i];
      if (a->kind != b->kind || a->offset != b->offset ||
          a->delta != b->delta || a->len != b->len ||
          (a->kind == TVK_CONST_SITE_UBO &&
           (a->set != b->set || a->binding != b->binding)))
         return false;
      int64_t value = (int64_t)(int32_t)words[i] + b->delta;
      if (value < 0 || value >= (int64_t)b->len)
         return false;
      values[i] = (uint32_t)value;
   }
   for (unsigned i = 0; i < n; i++) {
      nir_builder b = nir_builder_at(nir_before_def(found[i].index_def));
      nir_def_rewrite_uses(found[i].index_def, nir_imm_int(&b, values[i]));
   }
   return true;
}

/* ---- Variant contexts, background compile, draw-time selection ---- */

struct tvk_const_variant {
   uint32_t key[TVK_MAX_CONST_SITES];
   struct tvk_shader *shader;
};

struct tvk_const_ctx {
   unsigned refs;                 /* the base shader plus one per queued job */
   bool dead;                     /* base destroyed: publish nothing more */
   nir_shader *tmpl;              /* pristine NIR, cloned per job */
   struct vk_shader_compile_info info;   /* copied compile info (nir NULL) */
   struct vk_descriptor_set_layout **layouts;
   struct vk_pipeline_robustness_state robustness;
   struct VkPushConstantRange *push_ranges;
   struct vk_sampler_state *embedded;
   struct tvk_const_site sites[TVK_MAX_CONST_SITES];
   unsigned site_count;
   struct tvk_const_variant variants[TVK_MAX_CONST_VARIANTS];
   unsigned variant_count;
   uint32_t pending[TVK_MAX_CONST_VARIANTS][TVK_MAX_CONST_SITES];
   unsigned pending_count;
};

#define TVK_CONST_QUEUE 16
struct tvk_const_job {
   struct tvk_const_ctx *ctx;
   uint32_t key[TVK_MAX_CONST_SITES];
};
struct tvk_const_state {
   mtx_t lock;
   cnd_t cond;
   struct tvk_const_job queue[TVK_CONST_QUEUE];
   unsigned q_head, q_count;
};

static __thread bool tvk_const_busy;   /* the worker is compiling a variant */

/* A flag on the BO, not a list on the device (2026-12-29): several threads record at once, and this runs for every
 * write even with the feature off. */
void
tvk_const_index_note_write(struct tvk_bo *bo)
{
   if (bo && !__atomic_load_n(&bo->gpu_written, __ATOMIC_RELAXED))
      __atomic_store_n(&bo->gpu_written, true, __ATOMIC_RELAXED);
}

static bool
tvk_const_bo_written(const struct tvk_bo *bo)
{
   return __atomic_load_n(&bo->gpu_written, __ATOMIC_RELAXED);
}

/* Read one site's word at record time.
 *
 * Finality: a PUSH word is memcpy'd out of the command buffer's own
 * recorded push storage (ds->push), which only vkCmdPushConstants writes,
 * on this CPU, during recording; the chip only ever reads the uploaded
 * copy. A UBO word is read from the descriptor BO's host mapping, and
 * only if that BO has never been referenced for a GPU write: every GPU
 * write in this driver (shader stores, copies, fills, clears, render
 * targets, transform feedback) passes through tvk_cmd_ref_bo with
 * write=true at record time, which sets bo->gpu_written, never cleared.
 * What remains is the
 * ordinary Vulkan contract: the host does not rewrite a buffer
 * unsynchronised while recorded draws using it are still pending.
 * Anything unknown -- missing descriptor, unmapped or ever-written BO,
 * out-of-range word -- returns false and the draw uses the plain shader. */
static bool
tvk_const_fetch_word(struct tvk_device *dev, const struct tvk_desc_state *ds,
                     const struct tvk_const_site *site, uint32_t *word)
{
   if (site->kind == TVK_CONST_SITE_PUSH) {
      if (site->offset + 4 > TVK_MAX_PUSH)
         return false;
      memcpy(word, ds->push + site->offset, 4);
      return true;
   }
   if (site->set >= TVK_MAX_SETS)
      return false;
   const struct tvk_descriptor_set *set = ds->sets[site->set];
   if (!set || !set->layout || site->binding >= set->layout->binding_count)
      return false;
   const struct tvk_descriptor_set_binding *bd = &set->layout->binding[site->binding];
   struct tvk_bo *bo;
   uint64_t at;   /* GPU address of the word */
   if (bd->type == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK) {
      bo = &set->inl;
      if (!bo->map || tvk_const_bo_written(bo))
         return false;
      if (bd->inline_off + site->offset + 4 > set->inl.size)
         return false;
      memcpy(word, (const char *)bo->map + bd->inline_off + site->offset, 4);
      return true;
   }
   if (bd->type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER &&
       bd->type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
      return false;
   if (bd->count != 1 || bd->desc_index >= set->layout->desc_count)
      return false;
   const struct tvk_descriptor *d = &set->desc[bd->desc_index];
   if (!d->bo || !d->range)
      return false;
   at = d->addr + site->offset;
   if (bd->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) {
      if (bd->dynamic_index >= TVK_MAX_DYNAMIC)
         return false;
      at += ds->dynamic[site->set][bd->dynamic_index];
   }
   if (at < d->addr || at - d->addr + 4 > d->range)
      return false;
   bo = d->bo;
   if (tvk_const_bo_written(bo))
      return false;
   const char *base = bo->map ? (const char *)bo->map : (const char *)bo->host;
   if (!base)
      return false;
   memcpy(word, base + (at - bo->offset), 4);
   return true;
}

static void
tvk_const_ctx_free(struct tvk_device *dev, struct tvk_const_ctx *ctx)
{
   for (unsigned i = 0; i < ctx->variant_count; i++)
      vk_shader_destroy(&dev->vk, &ctx->variants[i].shader->vk, &dev->vk.alloc);
   ralloc_free(ctx->tmpl);
   if (ctx->layouts) {
      for (uint32_t i = 0; i < ctx->info.set_layout_count; i++)
         if (ctx->layouts[i])
            vk_descriptor_set_layout_unref(&dev->vk, ctx->layouts[i]);
      free(ctx->layouts);
   }
   free(ctx->push_ranges);
   free(ctx->embedded);
   free(ctx);
}

static void
tvk_const_ctx_mark_dead(struct tvk_device *dev, struct tvk_const_ctx *ctx)
{
   struct tvk_const_state *st = dev->const_state;
   if (!st)
      return;
   mtx_lock(&st->lock);
   ctx->dead = true;
   mtx_unlock(&st->lock);
}

static void
tvk_const_ctx_release(struct tvk_device *dev, struct tvk_const_ctx *ctx)
{
   struct tvk_const_state *st = dev->const_state;
   if (!st)
      return;
   mtx_lock(&st->lock);
   bool last = --ctx->refs == 0;
   mtx_unlock(&st->lock);
   if (last)
      tvk_const_ctx_free(dev, ctx);
}

static void
tvk_const_compile_job(struct tvk_device *dev, struct tvk_const_ctx *ctx,
                      const uint32_t *key)
{
   nir_shader *nir = nir_shader_clone(NULL, ctx->tmpl);
   struct vk_shader *out = NULL;
   VkResult result = VK_ERROR_UNKNOWN;
   if (nir && tvk_const_index_bake(nir, ctx->sites, ctx->site_count, key)) {
      struct vk_shader_compile_info info = ctx->info;
      info.nir = nir;
      tvk_const_busy = true;
      result = tvk_compile_shader(dev, &info, NULL, &dev->vk.alloc, &out);
      tvk_const_busy = false;
      /* tvk_compile_shader consumes info.nir */
   } else {
      ralloc_free(nir);
   }
   struct tvk_const_state *st = dev->const_state;
   unsigned ready_instrs = 0, ready_bytes = 0;
   mtx_lock(&st->lock);
   for (unsigned i = 0; i < ctx->pending_count; i++) {
      if (!memcmp(ctx->pending[i], key, ctx->site_count * sizeof(uint32_t))) {
         if (i + 1 < ctx->pending_count)
            memmove(ctx->pending[i], ctx->pending[i + 1],
                    (ctx->pending_count - i - 1) * sizeof(ctx->pending[0]));
         ctx->pending_count--;
         break;
      }
   }
   if (result == VK_SUCCESS && out) {
      struct tvk_shader *variant = container_of(out, struct tvk_shader, vk);
      if (!ctx->dead && ctx->variant_count < TVK_MAX_CONST_VARIANTS) {
         memcpy(ctx->variants[ctx->variant_count].key, key, sizeof(ctx->variants[0].key));
         ctx->variants[ctx->variant_count].shader = variant;
         ctx->variant_count++;
         ready_instrs = variant->instrs;
         ready_bytes = variant->code_size;
      } else {
         vk_shader_destroy(&dev->vk, out, &dev->vk.alloc);
      }
   }
   mtx_unlock(&st->lock);
   if (ready_instrs)
      tvk_report("tvk: const-index variant ready, %u instructions, %u bytes",
                 ready_instrs, ready_bytes);
   tvk_const_ctx_release(dev, ctx);
}

static int
tvk_const_worker(void *data)
{
   struct tvk_device *dev = data;
   struct tvk_const_state *st = dev->const_state;
   for (;;) {
      mtx_lock(&st->lock);
      while (!st->q_count)
         cnd_wait(&st->cond, &st->lock);
      struct tvk_const_job job = st->queue[st->q_head];
      st->q_head = (st->q_head + 1) % TVK_CONST_QUEUE;
      st->q_count--;
      mtx_unlock(&st->lock);
      tvk_const_compile_job(dev, job.ctx, job.key);
   }
   return 0;
}

/* Creates the worker state on first use. Pipeline creation is
 * single-threaded in this layer, so the check-and-create needs no lock;
 * the draw path never creates state. */
static bool
tvk_const_ensure_state(struct tvk_device *dev)
{
   if (dev->const_state)
      return true;
   struct tvk_const_state *st = calloc(1, sizeof(*st));
   if (!st)
      return false;
   mtx_init(&st->lock, mtx_plain);
   cnd_init(&st->cond);
   dev->const_state = st;
   thrd_t thread;
   if (thrd_create(&thread, tvk_const_worker, dev) != thrd_success) {
      dev->const_state = NULL;
      free(st);
      return false;
   }
   thrd_detach(thread);
   return true;
}

/* Attach a variant context to a freshly compiled shader. Takes ownership
 * of tmpl either way. */
static void
tvk_const_attach(struct tvk_device *dev, struct vk_shader *vk_shader,
                 struct vk_shader_compile_info *info, nir_shader *tmpl,
                 const struct tvk_const_site *sites, unsigned count)
{
   struct tvk_shader *sh = container_of(vk_shader, struct tvk_shader, vk);
   struct tvk_const_ctx *ctx = NULL;
   if (sh->gfx.min_sample_shading != 0.0f || !tvk_const_ensure_state(dev))
      goto out;
   ctx = calloc(1, sizeof(*ctx));
   if (!ctx)
      goto out;
   ctx->refs = 1;
   ctx->tmpl = tmpl;
   tmpl = NULL;
   ctx->info = *info;
   ctx->info.nir = NULL;   /* the worker clones the template per job */
   if (info->set_layout_count) {
      ctx->layouts = malloc(info->set_layout_count * sizeof(*ctx->layouts));
      if (!ctx->layouts)
         goto fail;
      for (uint32_t i = 0; i < info->set_layout_count; i++) {
         ctx->layouts[i] = info->set_layouts[i];
         if (ctx->layouts[i])
            vk_descriptor_set_layout_ref(ctx->layouts[i]);
      }
      ctx->info.set_layouts = (struct vk_descriptor_set_layout * const *)ctx->layouts;
   }
   if (info->robustness) {
      ctx->robustness = *info->robustness;
      ctx->info.robustness = &ctx->robustness;
   }
   if (info->push_constant_range_count) {
      ctx->push_ranges = malloc(info->push_constant_range_count * sizeof(*ctx->push_ranges));
      if (!ctx->push_ranges)
         goto fail;
      memcpy(ctx->push_ranges, info->push_constant_ranges,
             info->push_constant_range_count * sizeof(*ctx->push_ranges));
      ctx->info.push_constant_ranges = ctx->push_ranges;
   }
   if (info->embedded_sampler_count) {
      ctx->embedded = malloc(info->embedded_sampler_count * sizeof(*ctx->embedded));
      if (!ctx->embedded)
         goto fail;
      memcpy(ctx->embedded, info->embedded_samplers,
             info->embedded_sampler_count * sizeof(*ctx->embedded));
      ctx->info.embedded_samplers = ctx->embedded;
   }
   memcpy(ctx->sites, sites, count * sizeof(*sites));
   ctx->site_count = count;
   memcpy(sh->const_sites, sites, count * sizeof(*sites));
   sh->const_site_count = (uint8_t)count;
   sh->const_ctx = ctx;
   return;
fail:
   if (ctx->layouts) {
      for (uint32_t i = 0; i < info->set_layout_count; i++)
         if (ctx->layouts[i])
            vk_descriptor_set_layout_unref(&dev->vk, ctx->layouts[i]);
      free(ctx->layouts);
   }
   free(ctx->push_ranges);
   free(ctx->embedded);
   ralloc_free(ctx->tmpl);
   free(ctx);
out:
   ralloc_free(tmpl);
}

/* Draw-time selection: fetch the key words, return the baked variant if
 * one is ready, else the plain shader (queueing one background compile).
 * Never compiles, never waits. */
const struct tvk_shader *
tvk_const_index_select(struct tvk_cmd_buffer *cmd, const struct tvk_shader *sh,
                       const struct tvk_desc_state *ds)
{
   if (!sh || !sh->const_ctx)
      return sh;
   struct tvk_device *dev = container_of(cmd->vk.base.device, struct tvk_device, vk);
   struct tvk_const_state *st = dev->const_state;
   if (!st)
      return sh;
   struct tvk_const_ctx *ctx = sh->const_ctx;
   uint32_t key[TVK_MAX_CONST_SITES];
   for (unsigned i = 0; i < ctx->site_count; i++) {
      uint32_t w;
      if (!tvk_const_fetch_word(dev, ds, &ctx->sites[i], &w))
         return sh;
      int64_t v = (int64_t)(int32_t)w + ctx->sites[i].delta;
      if (v < 0 || v >= (int64_t)ctx->sites[i].len)
         return sh;
      key[i] = w;
   }
   const struct tvk_shader *hit = NULL;
   mtx_lock(&st->lock);
   for (unsigned i = 0; i < ctx->variant_count && !hit; i++)
      if (!memcmp(ctx->variants[i].key, key, ctx->site_count * sizeof(uint32_t)))
         hit = ctx->variants[i].shader;
   if (!hit && ctx->variant_count + ctx->pending_count < TVK_MAX_CONST_VARIANTS) {
      bool queued = false;
      for (unsigned i = 0; i < ctx->pending_count; i++)
         if (!memcmp(ctx->pending[i], key, ctx->site_count * sizeof(uint32_t)))
            queued = true;
      if (!queued && st->q_count < TVK_CONST_QUEUE) {
         struct tvk_const_job *job = &st->queue[(st->q_head + st->q_count) % TVK_CONST_QUEUE];
         job->ctx = ctx;
         memcpy(job->key, key, sizeof(job->key));
         st->q_count++;
         memcpy(ctx->pending[ctx->pending_count], key, sizeof(ctx->pending[0]));
         ctx->pending_count++;
         ctx->refs++;
         cnd_signal(&st->cond);
      }
   }
   mtx_unlock(&st->lock);
   return hit ? hit : sh;
}

/* Always keep the ordinary shader. No draw may trigger compilation. */
static VkResult
tvk_compile_shader(struct tvk_device *dev, struct vk_shader_compile_info *info,
                   const struct vk_graphics_pipeline_state *state,
                   const VkAllocationCallbacks *allocator, struct vk_shader **out)
{
   if (tvk_watch) tvk_watch("nir-clone", info->stage);
   /* Constant-index variants: keep a pristine clone to specialise from. */
   nir_shader *ci_tmpl = NULL;
   struct tvk_const_site ci_sites[TVK_MAX_CONST_SITES];
   unsigned ci_count = 0;
   if (!tvk_const_busy && tvk_const_index_on() && info->nir) {
      ci_tmpl = nir_shader_clone(NULL, info->nir);
      if (ci_tmpl) {
         ci_count = tvk_const_index_find(ci_tmpl, ci_sites);
         if (!ci_count) {
            ralloc_free(ci_tmpl);
            ci_tmpl = NULL;
         }
      }
   }
   struct vk_shader_compile_info alt = *info;
   mesa_shader_stage stage = info->nir->info.stage;
   alt.nir = (stage == MESA_SHADER_VERTEX || stage == MESA_SHADER_FRAGMENT) &&
             tvk_usa_global(info->nir) ? nir_shader_clone(NULL, info->nir) : NULL;
   VkResult result = tvk_compile_variant(dev, info, false, state, allocator, out);
   /* la variante rápida duplica el trabajo de generación: con un shader grande se salta */
   const bool grande = result == VK_SUCCESS && alt.nir && !tvk_valve_disabled() &&
                       container_of(*out, struct tvk_shader, vk)->instrs > TVK_MAX_INSTRS_OK;
   if (result != VK_SUCCESS || !alt.nir || grande) {
      ralloc_free(alt.nir);
      if (result == VK_SUCCESS) {
         tvk_watch_facts(*out);
         if (ci_tmpl)
            tvk_const_attach(dev, *out, info, ci_tmpl, ci_sites, ci_count);
      } else {
         ralloc_free(ci_tmpl);
      }
      return result;
   }
   struct vk_shader *child;
   struct vk_shader_compile_info literal = alt;
   literal.nir = NULL;
   /* Limit extra compilation to small fragment programs. Both measured
    * passes fit in 8 KiB. Keep normal and unaligned paths on every miss. */
   if (stage == MESA_SHADER_FRAGMENT && tvk_literal_fs() &&
       container_of(*out, struct tvk_shader, vk)->code_size <= 8192)
      literal.nir = nir_shader_clone(NULL, alt.nir);
   if (tvk_compile_variant(dev, &alt, true, state, allocator, &child) == VK_SUCCESS) {
      struct tvk_shader *sh = container_of(*out, struct tvk_shader, vk);
      sh->fast = container_of(child, struct tvk_shader, vk);
      sh->vk.scratch_size = MAX2(sh->vk.scratch_size, child->scratch_size);
      if (literal.nir) {
         struct vk_shader *third;
         VkResult r = tvk_compile_variant(dev, &literal, 2, state, allocator, &third);
         literal.nir = NULL; /* compile consumes the clone even on failure */
         if (r == VK_SUCCESS) {
            struct tvk_shader *variant = container_of(third, struct tvk_shader, vk);
            if (!variant->tls_space && variant->code_size <= sh->fast->code_size)
               sh->fast->fast = variant;
            else
               tvk_shader_destroy(&dev->vk, third, allocator);
         }
      }
   }
   ralloc_free(literal.nir);
   tvk_watch_facts(*out);
   if (ci_tmpl)
      tvk_const_attach(dev, *out, info, ci_tmpl, ci_sites, ci_count);
   return result;
}

static VkResult
tvk_compile_shaders(struct vk_device *vk_dev, uint32_t shader_count,
                    struct vk_shader_compile_info *infos,
                    const struct vk_graphics_pipeline_state *state,
                    const struct vk_features *enabled_features,
                    const VkAllocationCallbacks *pAllocator,
                    struct vk_shader **shaders_out)
{
   struct tvk_device *dev = container_of(vk_dev, struct tvk_device, vk);
   VkResult result = VK_SUCCESS;

   for (uint32_t i = 0; i < shader_count; i++) {
      if (result == VK_SUCCESS)
         result = tvk_compile_shader(dev, &infos[i], state, pAllocator, &shaders_out[i]);
      else
         ralloc_free(infos[i].nir);
      if (result != VK_SUCCESS)
         shaders_out[i] = NULL;
   }
   if (result != VK_SUCCESS) {
      for (uint32_t i = 0; i < shader_count; i++) {
         if (shaders_out[i]) {
            vk_shader_destroy(vk_dev, shaders_out[i], pAllocator);
            shaders_out[i] = NULL;
         }
      }
   }
   return result;
}

/* Fragment shader vacío para los pipelines que no tienen (rasterizer discard, solo transform feedback) */
struct tvk_shader *
tvk_fs_vacio(struct tvk_device *dev)
{
   struct tvk_shader *sh = p_atomic_read(&dev->fs_vacio);
   if (sh)
      return sh;
   struct tvk_physical_device *pdev = tvk_device_physical(dev);
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT,
                                                  tvk_get_nir_options(&pdev->vk, MESA_SHADER_FRAGMENT, NULL),
                                                  "tvk_vacio");
   nir_shader_gather_info(b.shader, b.impl);
   struct vk_shader_compile_info info = { .stage = MESA_SHADER_FRAGMENT, .nir = b.shader };
   struct vk_shader *out = NULL;
   if (tvk_compile_shader(dev, &info, NULL, &dev->vk.alloc, &out) != VK_SUCCESS)
      return NULL;
   sh = container_of(out, struct tvk_shader, vk);
   struct tvk_shader *old = p_atomic_cmpxchg(&dev->fs_vacio, NULL, sh);
   if (old) {
      tvk_shader_destroy(&dev->vk, &sh->vk, &dev->vk.alloc);
      return old;
   }
   return sh;
}

static void
tvk_cmd_bind_shaders(struct vk_command_buffer *vk_cmd, uint32_t stage_count,
                     const mesa_shader_stage *stages, struct vk_shader ** const shaders)
{
   struct tvk_cmd_buffer *cmd = container_of(vk_cmd, struct tvk_cmd_buffer, vk);
   for (uint32_t i = 0; i < stage_count; i++) {
      struct tvk_shader *sh = shaders[i] ? container_of(shaders[i], struct tvk_shader, vk) : NULL;
      switch (stages[i]) {
      case MESA_SHADER_COMPUTE:
         cmd->cs.shader = sh;
         break;
      case MESA_SHADER_VERTEX:
         cmd->gfx.vs = sh;
         cmd->gfx.dirty |= TVK_DIRTY_SHADERS;
         break;
      case MESA_SHADER_GEOMETRY:
         cmd->gfx.gs = sh;
         cmd->gfx.dirty |= TVK_DIRTY_SHADERS;
         break;
      case MESA_SHADER_FRAGMENT:
         cmd->gfx.fs = sh;
         cmd->gfx.dirty |= TVK_DIRTY_SHADERS;
         break;
      default:
         break;
      }
   }
}

const struct vk_device_shader_ops tvk_device_shader_ops = {
   .get_nir_options = tvk_get_nir_options,
   .get_spirv_options = tvk_get_spirv_options,
   .preprocess_nir = tvk_preprocess_nir,
   .hash_state = tvk_hash_state,
   .compile = tvk_compile_shaders,
   .deserialize = tvk_deserialize,
   .cmd_bind_shaders = tvk_cmd_bind_shaders,
   .cmd_set_dynamic_graphics_state = vk_cmd_set_dynamic_graphics_state,
};
