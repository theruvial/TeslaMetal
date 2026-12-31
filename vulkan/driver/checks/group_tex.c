/* TVK_GROUP_TEX only reorders: with a limit of 4, four reads start before the first result is used, a read that needs
 * an earlier result still comes after it, and nothing is added or lost (2026-12-30). */
#include "tvk_shader.c"

static nir_def *read_at(nir_builder *b, nir_def *at)
{
   nir_tex_instr *t = nir_tex_instr_create(b->shader, 1);
   t->op = nir_texop_tex;
   t->sampler_dim = GLSL_SAMPLER_DIM_2D;
   t->coord_components = 2;
   t->dest_type = nir_type_float32;
   t->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, at);
   nir_def_init(&t->instr, &t->def, 4, 32);
   nir_builder_instr_insert(b, &t->instr);
   return &t->def;
}

/* Reads and arithmetic in order, as a string of t and a; returns the number of instructions. */
static unsigned order(nir_shader *s, char *out)
{
   unsigned n = 0, all = 0;
   nir_foreach_block(block, nir_shader_get_entrypoint(s)) {
      nir_foreach_instr(instr, block) {
         all++;
         if (instr->type == nir_instr_type_tex)
            out[n++] = 't';
         else if (instr->type == nir_instr_type_alu && nir_instr_as_alu(instr)->op == nir_op_fadd)
            out[n++] = 'a';
      }
   }
   out[n] = 0;
   return all;
}

int main(void)
{
   glsl_type_singleton_init_or_ref();
   tvk_opts_chipset = 0xaf;
   tvk_init_nir_options();
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, &tvk_nir_opts[MESA_SHADER_FRAGMENT], "group");
   nir_def *at = nir_channels(&b, nir_load_frag_coord(&b), 3);
   nir_def *sum = read_at(&b, at);
   for (unsigned i = 1; i < 6; i++)
      sum = nir_fadd(&b, sum, read_at(&b, nir_fadd_imm(&b, at, i)));
   /* a read whose place comes from the sum: the sum has to be made first */
   sum = nir_fadd(&b, sum, read_at(&b, nir_channels(&b, sum, 3)));
   nir_variable *out = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out");
   out->data.location = FRAG_RESULT_DATA0;
   nir_store_var(&b, out, sum, 15);
   char before[64], after[64];
   const unsigned n = order(b.shader, before);
   tvk_group_tex_reads(b.shader, 4);
   const unsigned m = order(b.shader, after);
   nir_validate_shader(b.shader, "after grouping");
   printf("%s -> %s\n", before, after);
   /* first: reads started before the first arithmetic that follows a read (coordinate adds depend on none) */
   unsigned first = 0, reads = 0;
   for (const char *c = after; *c; c++) {
      reads += *c == 't';
      if (*c == 'a' && c != after && c[-1] == 't' && c[1] != 't' && !first)
         first = reads;
   }
   if (n != m || first < 4 || reads != 7 || after[strlen(after) - 1] != 'a') {
      puts("FAIL: reads_are_grouped_and_nothing_else_changes");
      return 1;
   }
   puts("PASS: reads_are_grouped_and_nothing_else_changes");
   return 0;
}
