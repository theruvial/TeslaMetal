/* A direct constant read is "low address byte in c0 + fixed offset" (tvk_promote_constant). The offset belongs in the
 * instruction: otherwise every distinct offset costs an add and an address load per pixel (2026-12-30, measured on
 * our own blur-like shaders: 10 of 93 instructions). Only that shape may be folded. */
#include "tvk_shader.c"

/* The low byte is read from c0 word offset `at`; four vec4 reads at low + first, first + 16, ... */
static unsigned compile(unsigned at, unsigned first)
{
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, &tvk_nir_opts[MESA_SHADER_FRAGMENT], "offset");
   nir_def *low = nir_load_ubo(&b, 1, 32, nir_imm_int(&b, 0), nir_imm_int(&b, at), .align_mul = 4, .range = 4096);
   nir_def *sum = nir_imm_vec4(&b, 0, 0, 0, 0);
   for (unsigned i = 0; i < 4; i++)
      sum = nir_fadd(&b, sum, nir_load_ubo(&b, 4, 32, nir_imm_int(&b, 1), nir_iadd_imm(&b, low, first + 16 * i),
                                           .align_mul = 4, .range = 4096));
   nir_variable *out = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out");
   out->data.location = FRAG_RESULT_DATA0;
   nir_store_var(&b, out, sum, 15);
   nir_shader_gather_info(b.shader, nir_shader_get_entrypoint(b.shader));
   struct tvk_shader sh = { .ubo_count = 1 };
   struct tvk_slot_map map = { .sh = &sh, .global = -1 };
   tvk_lower_nir(b.shader, &map, false, false, 0);
   NIR_PASS(_, b.shader, nir_shader_intrinsics_pass, tvk_lower_final_instr, nir_metadata_control_flow, NULL);
   struct nv50_ir_prog_info pi = { .type = MESA_SHADER_FRAGMENT, .target = 0xaf, .optLevel = 3,
                                   .assignSlots = tvk_assign_slots };
   struct nv50_ir_prog_info_out po = { .driverPriv = &sh.gfx };
   pi.bin.nir = b.shader;
   pi.io.auxCBSlot = 15;
   if (nv50_ir_generate_code(&pi, &po) || !po.bin.codeSize)
      abort();
   ralloc_free(b.shader);
   return po.bin.codeSize;
}

int main(void)
{
   glsl_type_singleton_init_or_ref();
   tvk_opts_chipset = 0xaf;
   tvk_init_nir_options();
   const unsigned direct = compile(TVK_MAX_PUSH, 0), other = compile(4, 0), far = compile(TVK_MAX_PUSH, 512);
   printf("direct %u, other shape %u, large offset %u bytes\n", direct, other, far);
   if (!(direct < other) || far != other) {
      puts("FAIL: a_direct_constant_offset_is_folded_and_nothing_else_is");
      return 1;
   }
   puts("PASS: a_direct_constant_offset_is_folded_and_nothing_else_is");
   return 0;
}
