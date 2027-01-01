"""Link more varyings than the chip's result map takes, with the real linkage helper (2027-01-01 review).

The tables hold 16 entries and the map 64 components. Counts past either used to be stored and looped over as they
came: the linkage wrote past map[64] on the stack and told the chip a map size above 64.
"""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
header = (here/'tvk_private.h').read_text(encoding='utf8')
draw = (here/'tvk_cmd_draw.c').read_text(encoding='utf8')
shader = (here/'tvk_shader.c').read_text(encoding='utf8')
structs = header[header.index('struct tvk_varying {'):header.index('#define TVK_FP_PER_SAMPLE')]
linkage = draw[draw.index('static int\ntvk_vec4_map('):draw.index('static void\ntvk_emit_programs(')]
program = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
""" + structs + r"""
struct tvk_cmd_buffer { uint32_t words[64][40]; unsigned method[64], count[64], n; };
enum { S3D=3, TGSI_SEMANTIC_PRIMID=9, TGSI_SEMANTIC_LAYER=22, TGSI_SEMANTIC_VIEWPORT_INDEX=21, TGSI_SEMANTIC_GENERIC=5,
       NV50_3D_VP_RESULT_MAP_SIZE=1, NV50_3D_GP_RESULT_MAP_SIZE=2, NV50_3D_VP_GP_BUILTIN_ATTR_EN, NV50_3D_SEMANTIC_PRIM_ID,
       NV50_3D_GP_VIEWPORT_ID_ENABLE, NV50_3D_SEMANTIC_VIEWPORT, NV50_3D_LAYER, NV50_3D_FP_INTERPOLANT_CTRL,
       NV50_3D_GP_ENABLE, NV50_3D_CLIP_DISTANCE_ENABLE, NV50_3D_CLIP_DISTANCE_MODE, NV50_3D_POINT_SPRITE_ENABLE };
#define NV50_3D_VP_RESULT_MAP(i) 100
#define NV50_3D_GP_RESULT_MAP(i) 101
#define NV50_3D_NOPERSPECTIVE_BITMAP(i) 102
#define NV50_3D_STRMOUT_MAP(i) 103
#define NV50_3D_POINT_COORD_REPLACE_MAP(i) 104
static unsigned reports;
void tvk_report(const char *format, ...) { (void)format; reports++; }
static unsigned util_last_bit(unsigned v) { unsigned n = 0; while (v) { n++; v >>= 1; } return n; }
static uint32_t *tvk_cmd_mthd(struct tvk_cmd_buffer *cmd, unsigned sub, unsigned method, unsigned count) {
    assert(sub == S3D && cmd->n < 64 && count <= 32);
    cmd->method[cmd->n] = method; cmd->count[cmd->n] = count;
    memset(cmd->words[cmd->n], 0xee, sizeof cmd->words[cmd->n]);
    return cmd->words[cmd->n++];
}
static void tvk_cmd_1(struct tvk_cmd_buffer *cmd, unsigned sub, unsigned method, uint32_t v) {
    *tvk_cmd_mthd(cmd, sub, method, 1) = v;
}
""" + linkage + r"""
static const uint32_t *sent(const struct tvk_cmd_buffer *cmd, unsigned method, unsigned *count) {
    for (unsigned i = 0; i < cmd->n; i++)
        if (cmd->method[i] == method) { if (count) *count = cmd->count[i]; return cmd->words[i]; }
    assert(!"method not sent");
    return 0;
}
static void fill(struct tvk_gfx_prog *vp, struct tvk_gfx_prog *fp, unsigned inputs, unsigned clip) {
    memset(vp, 0, sizeof *vp); memset(fp, 0, sizeof *fp);
    vp->out[0] = (struct tvk_varying){ .mask = 0xf }; /* position */
    vp->out_nr = 1; vp->psiz = 0x30; vp->has_layer = vp->has_viewport = true; vp->layerid = 0x31; vp->viewportid = 0x32;
    vp->clip_enable = (uint8_t)((1u << clip) - 1); vp->clpd[0] = 4; vp->clpd[1] = 8;
    for (unsigned i = 0; i < inputs; i++)
        fp->in[fp->in_nr++] = (struct tvk_varying){ .id = i, .mask = 0xf, .sn = TGSI_SEMANTIC_GENERIC, .si = i, .linear = 1 };
}
static void test_a_full_set_of_inputs_fits_the_map_exactly(void) {
    struct tvk_gfx_prog vp, fp; struct tvk_cmd_buffer cmd = {0};
    fill(&vp, &fp, 15, 0); vp.has_layer = vp.has_viewport = false;
    tvk_emit_linkage(&cmd, &vp, &fp, false, false, false);
    assert(*sent(&cmd, NV50_3D_VP_RESULT_MAP_SIZE, 0) == 64 && !reports);
}
static void test_more_components_than_the_map_are_cut_to_the_map_and_reported(void) {
    struct tvk_gfx_prog vp, fp; struct tvk_cmd_buffer cmd = {0};
    unsigned count;
    fill(&vp, &fp, 16, 8); /* 4 + 8 + 64 + layer + viewport + point size = 79 */
    tvk_emit_linkage(&cmd, &vp, &fp, false, true, false);
    assert(*sent(&cmd, NV50_3D_VP_RESULT_MAP_SIZE, 0) == 64 && reports == 1);
    sent(&cmd, 100, &count); assert(count == 16);
    const uint32_t *ids = sent(&cmd, NV50_3D_GP_VIEWPORT_ID_ENABLE, 0);
    assert(ids[3] < 64 && (ids[4] >> 4) < 64);              /* layer and point size name nothing past the map */
    assert(*sent(&cmd, NV50_3D_SEMANTIC_VIEWPORT, 0) < 64);
    tvk_emit_linkage(&cmd, &vp, &fp, false, true, false);
    assert(reports == 1);                                    /* said once */
}
int main(void) {
    assert(sizeof ((struct tvk_gfx_prog *)0)->in / sizeof(struct tvk_varying) == TVK_MAX_VARYINGS);
    test_a_full_set_of_inputs_fits_the_map_exactly();
    test_more_components_than_the_map_are_cut_to_the_map_and_reported();
    return 0;
}
"""
# The compiler's counts may not be stored past the tables: both slot functions refuse first.
vertex = shader[shader.index('tvk_vertprog_assign_slots('):shader.index('tvk_fragprog_assign_slots(')]
refuse = vertex.index('info->numInputs > TVK_MAX_VARYINGS || info->numOutputs > TVK_MAX_VARYINGS')
assert refuse < vertex.index('prog->in_nr = info->numInputs;') and 'return -1;' in vertex[refuse:vertex.index('prog->in[i] =')]
fragment = shader[shader.index('tvk_fragprog_assign_slots('):shader.index('\ntvk_assign_slots(')]
assert 'if (j >= TVK_MAX_VARYINGS) {' in fragment and 'continue;\n         if (info->in[i].sn == TGSI_SEMANTIC_COLOR)' not in fragment
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp, 'test.c').write_text(program, encoding='utf8')
    subprocess.run([cc, '-std=c11', '-D_CRT_SECURE_NO_WARNINGS', '-Wall', '-Werror', '-Wno-unused-function', 'test.c', '-o', 'test.exe'],
                   cwd=tmp, check=True)
    subprocess.run([Path(tmp, 'test.exe')], check=True)
print('Varying tables and the result map stay inside their limits')
