/* No operand may be too large for its instruction field. 16-bit halves are numbered to 127, but the form with an
 * immediate has six bits, so a half above 63 named another register and a picture write left the picture
 * (320M, 2026-12-29). Our own blur kernel: it keeps every sample alive across the first image store, whose address
 * is put together from halves. Run with TVK_SKIP_PASSES=131072 (the old behaviour) it must fail. */
#include "tvk_shader.c"

static unsigned bad_fields;
static void count(const char *format, ...)
{
   if (strstr(format, "tvk field"))
      bad_fields++;
}

/* c1: {ivec4 offset_radius; ivec4 clip (x0,y0,x1,y1); vec4 weights[32]} */
static nir_def *cb(nir_builder *b, nir_def *off, unsigned n)
{
   return nir_load_ubo(b, n, 32, nir_imm_int(b, 1), off, .align_mul = 4, .range_base = 0, .range = ~0);
}

static nir_def *sample(nir_builder *b, nir_def *uv)
{
   nir_tex_instr *tex = nir_tex_instr_create(b->shader, 2);
   tex->op = nir_texop_txl;
   tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
   tex->dest_type = nir_type_float32;
   tex->coord_components = 2;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, uv);
   tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_lod, nir_imm_float(b, 0));
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(b, &tex->instr);
   return &tex->def;
}

static nir_def *fetch(nir_builder *b, nir_def *xy)
{
   nir_tex_instr *tex = nir_tex_instr_create(b->shader, 2);
   tex->op = nir_texop_txf;
   tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
   tex->dest_type = nir_type_float32;
   tex->coord_components = 2;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, xy);
   tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_lod, nir_imm_int(b, 0));
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(b, &tex->instr);
   return &tex->def;
}

/* tex_global: constants through a buffer address, read as a texture (1) or from a g[] slot (0) */
static int compile(unsigned taps, unsigned level, int tex_global)
{
   const nir_shader_compiler_options opts = tvk_nir_opts[MESA_SHADER_COMPUTE];
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, &opts, "blur2");
   b.shader->info.workgroup_size[0] = 8;
   b.shader->info.workgroup_size[1] = 8;
   b.shader->info.workgroup_size[2] = 1;

   nir_def *gid = nir_load_global_invocation_id(&b, 32);
   nir_def *head = cb(&b, nir_imm_int(&b, 0), 4);
   nir_def *clip = cb(&b, nir_imm_int(&b, 16), 4);
   nir_def *base = nir_load_push_constant(&b, 1, 64, nir_imm_int(&b, 0), .base = 0, .range = 8);
   nir_def *pos = nir_iadd(&b, nir_channels(&b, gid, 3), nir_channels(&b, head, 3));
   nir_def *fpos = nir_fadd_imm(&b, nir_i2f32(&b, pos), 0.5);
   nir_def *radius = nir_channel(&b, head, 2);

   nir_def *tap[40][4], *w[40];
   for (unsigned i = 0; i < taps; i++) {
      nir_def *di = nir_isub(&b, nir_imm_int(&b, i), radius);
      nir_def *uv = nir_vec2(&b, nir_fadd(&b, nir_channel(&b, fpos, 0), nir_i2f32(&b, di)), nir_channel(&b, fpos, 1));
      nir_def *s = i & 1 ? fetch(&b, nir_vec2(&b, nir_iadd(&b, nir_channel(&b, pos, 0), di), nir_channel(&b, pos, 1)))
                         : sample(&b, uv);
      for (unsigned c = 0; c < 4; c++)
         tap[i][c] = nir_channel(&b, s, c);
      w[i] = nir_load_global(&b, 1, 32, nir_iadd_imm(&b, base, 4 * i), .align_mul = 4);
   }
   nir_def *out[4];
   for (unsigned c = 0; c < 4; c++) {
      nir_def *sum = nir_imm_float(&b, 0), *lo = tap[0][c], *hi = tap[0][c];
      for (unsigned i = 0; i < taps; i++) {
         sum = nir_fadd(&b, sum, nir_fmul(&b, tap[i][c], w[i]));
         lo = nir_fmin(&b, lo, tap[taps - 1 - i][c]);
         hi = nir_fmax(&b, hi, tap[taps - 1 - i][c]);
      }
      out[c] = nir_fadd(&b, sum, nir_fmul_imm(&b, nir_fsub(&b, hi, lo), 0.125));
   }

   nir_variable *img[2];
   for (unsigned k = 0; k < 2; k++) {
      img[k] = nir_variable_create(b.shader, nir_var_image,
                                   glsl_image_type(GLSL_SAMPLER_DIM_2D, false, GLSL_TYPE_FLOAT), "img");
      img[k]->data.descriptor_set = 0;
      img[k]->data.binding = k;
      img[k]->data.image.format = PIPE_FORMAT_NONE;
   }
   nir_def *x = nir_channel(&b, pos, 0), *y = nir_channel(&b, pos, 1);
   nir_def *inside = nir_iand(&b,
      nir_iand(&b, nir_ige(&b, x, nir_channel(&b, clip, 0)), nir_ige(&b, y, nir_channel(&b, clip, 1))),
      nir_iand(&b, nir_ilt(&b, x, nir_channel(&b, clip, 2)), nir_ilt(&b, y, nir_channel(&b, clip, 3))));
   nir_push_if(&b, inside);
   for (unsigned k = 0; k < 2; k++) {
      /* the second picture is made from the samples after the first store, so that all of them are
       * live while the first store's address is put together from 16-bit halves */
      nir_def *v[4] = { out[0], out[1], out[2], out[3] };
      if (k)
         for (unsigned i = 0; i < taps; i++)
            for (unsigned c = 0; c < 4; c++)
               v[c] = nir_fmax(&b, v[c], tap[i][c]);
      nir_image_deref_store(&b, &nir_build_deref_var(&b, img[k])->def,
                            nir_vec4(&b, x, y, nir_imm_int(&b, 0), nir_imm_int(&b, 0)), nir_imm_int(&b, 0),
                            nir_vec(&b, v, 4), nir_imm_int(&b, 0), .image_dim = GLSL_SAMPLER_DIM_2D,
                            .format = PIPE_FORMAT_NONE, .src_type = nir_type_float32);
   }
   nir_pop_if(&b, NULL);
   nir_shader_gather_info(b.shader, nir_shader_get_entrypoint(b.shader));
   b.shader->info.num_images = 2;
   b.shader->info.num_textures = 2;
   b.shader->info.num_ubos = 2;

   struct tvk_shader sh = { .ubo_count = 1, .img_count = 2, .tex_count = 1, .smp_count = 1 };
   sh.vk.stage = MESA_SHADER_COMPUTE;
   struct tvk_slot_map map;
   memset(&map, 0xff, sizeof(map));
   memset(map.nb, 0, sizeof(map.nb));
   map.sh = &sh;
   map.overflow = false;
   map.nb[0] = 2;
   for (unsigned k = 0; k < 2; k++) {
      map.bnum[0][k] = k;
      map.img[0][k] = k;
   }
   map.global_tex = tex_global;
   if (tex_global)
      map.global = sh.tex_count++;
   else
      map.global = sh.ssbo_count++;
   tvk_lower_nir(b.shader, &map, false, false, false);
   NIR_PASS(_, b.shader, nir_shader_intrinsics_pass, tvk_lower_final_instr, nir_metadata_control_flow, NULL);
   struct nv50_ir_prog_info pi = {0};
   struct nv50_ir_prog_info_out po = {0};
   pi.type = MESA_SHADER_COMPUTE;
   pi.target = 0xaf;
   pi.bin.nir = b.shader;
   pi.bin.smemSize = TVK_SHARED_BASE;
   pi.optLevel = level;
   pi.io.auxCBSlot = 15;
   pi.io.bufInfoBase = TVK_CB_AUX_BUF_INFO(0);
   pi.io.membarOffset = TVK_CB_AUX_MEMBAR_OFFSET;
   pi.io.gmemMembar = 15;
   pi.io.msInfoCBSlot = 15;
   pi.io.msInfoBase = TVK_CB_AUX_MS_OFFSET;
   pi.io.sampleInfoBase = TVK_CB_AUX_SAMPLE_OFFSET;
   pi.io.suInfoBase = TVK_CB_AUX_TEX_MS_OFFSET;
   pi.prop.cp.inputOffset = 0x14;
   pi.assignSlots = tvk_assign_slots;
   po.driverPriv = &sh.gfx;
   bad_fields = 0;
   int ret = nv50_ir_generate_code(&pi, &po);
   printf("level %u, constants %s: result %d, %u field messages\n", level, tex_global ? "as texture" : "in g[]",
          ret, bad_fields);
   free(po.bin.code);
   free(po.bin.relocData);
   free(po.bin.fixupData);
   ralloc_free(b.shader);
   return ret || bad_fields;
}

int main(void)
{
   setenv("TVK_CHECK_FIELDS", "1", 1);
   glsl_type_singleton_init_or_ref();
   tvk_opts_chipset = 0xaf;
   tvk_init_nir_options();
   tvk_codegen_log = count;
   int bad = 0;
   for (unsigned level = 1; level <= 3; level += 2)
      for (int tex = 0; tex < 2; tex++)
         bad |= compile(tex ? 16 : 12, level, tex);
   glsl_type_singleton_decref();
   puts(bad ? "FAIL: an operand does not fit its field" : "PASS");
   return bad;
}
