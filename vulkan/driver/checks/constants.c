/* Compile the same fragment shader twice through the driver's NIR passes.
 * Keep every vector live and include one unrelated texture fetch. */
#include "tvk_shader.c"

static void check_ranges(void)
{
   struct tvk_direct_list list = { .count = 1, .items = {{8, 16, 0x80000000, 65536, 0x40104}} };
   struct tvk_constant key = {8, 16, 0x80000000, 65532};
   if (tvk_constant_address(&list, key) != 0x40104)
      abort();
   key.end = 65536;
   if (tvk_constant_address(&list, key))
      abort();
   list.items[0].address = 0x50000;
   if (tvk_constant_address(&list, key) != 0x50000)
      abort();
   list.items[0].size--;
   if (tvk_constant_address(&list, key))
      abort();
   key.end = 4;
   key.field = TVK_DIRECT_PUSH;
   if (tvk_constant_address(&list, key))
      abort();
   key.field = 16;
   list.items[0].address++;
   if (tvk_constant_address(&list, key))
      abort();
}

/* Unknown vertex offsets and non-word reads must reach the old lowering. */
static void check_fetch_fallback(void)
{
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_VERTEX,
      &tvk_nir_opts[MESA_SHADER_VERTEX], "fallback");
   nir_def *base = nir_load_push_constant(&b, 1, 64, nir_imm_int(&b, 0), .range = 8);
   nir_def *index = nir_u2u64(&b, nir_load_vertex_id(&b));
   nir_load_global(&b, 1, 32, nir_iadd(&b, base, index), .align_mul = 4);
   nir_load_global(&b, 1, 8, base, .align_mul = 1);
   nir_load_global(&b, 1, 16, base, .align_mul = 2);
   nir_load_global(&b, 1, 64, base, .align_mul = 8);
   nir_load_global(&b, 1, 32, nir_iadd_imm(&b, base, 65536), .align_mul = 4);
   struct tvk_shader sh = {0};
   struct tvk_promotion pass = { &sh, false };
   bool changed = false;
   NIR_PASS(changed, b.shader, nir_shader_intrinsics_pass, tvk_promote_constant,
            nir_metadata_control_flow, &pass);
   if (changed || sh.constant_count)
      abort();
   nir_load_global(&b, 1, 32, base, .align_mul = 4);
   sh.ubo_count = TVK_MAX_UBOS;
   NIR_PASS(changed, b.shader, nir_shader_intrinsics_pass, tvk_promote_constant,
            nir_metadata_control_flow, &pass);
   if (changed || sh.constant_count)
      abort();
   ralloc_free(b.shader);
}

static unsigned compile(unsigned fast, bool table, unsigned *size)
{
   const nir_shader_compiler_options opts = tvk_nir_opts[MESA_SHADER_FRAGMENT];
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, &opts, "constants");
   nir_def *base = nir_load_push_constant(&b, 1, 64, nir_imm_int(&b, 0), .base = 8, .range = 8);
   if (table) {
      nir_def *pair = nir_load_global(&b, 2, 32, nir_iadd_imm(&b, base, 16), .align_mul = 8);
      base = nir_pack_64_2x32(&b, pair);
   }
   nir_def *sum = tvk_global_block(&b, 0, nir_imm_int(&b, 32));
   for (unsigned k = 0; k < 2; k++) {
      nir_variable *index = nir_local_variable_create(b.impl, glsl_uint_type(), "index");
      nir_variable *acc = nir_local_variable_create(b.impl, glsl_uvec4_type(), "acc");
      nir_store_var(&b, index, nir_imm_int(&b, 0), 1);
      nir_store_var(&b, acc, sum, 15);
      nir_loop *loop = nir_push_loop(&b);
      nir_def *i = nir_load_var(&b, index);
      nir_break_if(&b, nir_uge_imm(&b, i, 5));
      nir_def *start = nir_iadd_imm(&b, base, 0x80000000ull + k*80);
      nir_def *addr = nir_iadd(&b, start, nir_u2u64(&b, nir_imul_imm(&b, i, 16)));
      nir_def *v = nir_load_global(&b, 4, 32, addr, .align_mul = 16);
      nir_store_var(&b, acc, nir_iadd(&b, nir_load_var(&b, acc), v), 15);
      nir_store_var(&b, index, nir_iadd_imm(&b, i, 1), 1);
      nir_pop_loop(&b, loop);
      sum = nir_load_var(&b, acc);
   }
   for (unsigned i = 10; i < 17; i++) {
      nir_def *addr = nir_iadd_imm(&b, base, 0x80000000ull + i*16);
      nir_def *v = nir_load_global(&b, i == 16 ? 1 : 4, 32, addr, .align_mul = 16);
      sum = nir_iadd(&b, sum, v);
   }
   nir_variable *out = nir_variable_create(b.shader, nir_var_shader_out, glsl_uvec4_type(), "out");
   out->data.location = FRAG_RESULT_DATA0;
   nir_store_var(&b, out, sum, 15);
   nir_shader_gather_info(b.shader, nir_shader_get_entrypoint(b.shader));
   struct tvk_shader sh = { .ubo_count = 2 };
   struct tvk_slot_map map = { .sh = &sh, .global = 1, .global_tex = true };
   tvk_lower_nir(b.shader, &map, false, false, fast);
   unsigned fetches = tvk_measure(b.shader).tex;
   if (fast && (sh.constant_count != 1 || sh.constants[0].end != 260 ||
                sh.constants[0].field != (table ? 16 : TVK_DIRECT_PUSH) ||
                sh.constants[0].push != 8 || sh.constants[0].bias != 0x80000000))
      abort();
   NIR_PASS(_, b.shader, nir_shader_intrinsics_pass, tvk_lower_final_instr, nir_metadata_control_flow, NULL);
   struct nv50_ir_prog_info pi = { .type = MESA_SHADER_FRAGMENT, .target = tvk_opts_chipset,
                                   .optLevel = 3, .assignSlots = tvk_assign_slots };
   struct nv50_ir_prog_info_out po = { .driverPriv = &sh.gfx };
   pi.bin.nir = b.shader;
   pi.io.auxCBSlot = 15;
   if (nv50_ir_generate_code(&pi, &po) || !po.bin.codeSize)
      abort();
   printf("%s Tesla code: %u bytes\n", fast == 2 ? "Literal" : fast ? "Fast" : "Normal", po.bin.codeSize);
   *size = po.bin.codeSize;
   free(po.bin.code);
   free(po.bin.relocData);
   free(po.bin.fixupData);
   ralloc_free(b.shader);
   return fetches;
}

/* A cache written without literal variants must not serve a run that wants them. */
static void check_cache_identity(void)
{
   unsetenv("TVK_LITERAL_FS");
   const uint8_t off = tvk_cache_abi();
   setenv("TVK_LITERAL_FS", "1", 1);
   if (off != 2 || tvk_cache_abi() == off)
      abort();
   unsetenv("TVK_LITERAL_FS");
}

int main(void)
{
   glsl_type_singleton_init_or_ref();
   tvk_opts_chipset = 0xaf;
   tvk_init_nir_options();
   check_ranges();
   check_fetch_fallback();
   check_cache_identity();
   unsigned normal, fast, literal, table;
   unsigned before = compile(0, false, &normal), after = compile(1, false, &fast);
   unsigned fixed = compile(2, false, &literal), indirect = compile(1, true, &table);
   printf("Table variant fetches: %u\n", indirect);
   printf("Fragment NIR fetches: %u before, %u after\n", before, after);
   glsl_type_singleton_decref();
   return before != 18 || after != 1 || indirect != 1 || fixed != 1 || literal >= fast;
}
