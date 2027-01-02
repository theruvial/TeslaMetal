"""Counts that index fixed tables are checked before they are used (2027-01-01 review).

A set layout's binding numbers are the program's: one past the largest wrapped the binding count to zero and the
bindings were written outside the layout. A shader from the cache brings its own counts, and they were taken as they
were. The real helpers are compiled here; their callers need Mesa's runtime, so those are source checks.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile

here = Path(__file__).resolve().parent
header = (here/'tvk_private.h').read_text(encoding='utf8')
layout = (here/'tvk_descriptor.c').read_text(encoding='utf8')
shader = (here/'tvk_shader.c').read_text(encoding='utf8')
limits = ''.join(re.search(r'#define %s +\d+' % name, header).group(0) + '\n' for name in
                 ('TVK_MAX_SSBOS', 'TVK_MAX_UBOS', 'TVK_MAX_IMAGES', 'TVK_MAX_TEXTURES', 'TVK_MAX_VARYINGS',
                  'TVK_MAX_CONST_SITES'))
number = re.search(r'#define TVK_MAX_BINDING_NUMBER.*', layout).group(0)
counted = layout[layout.index('static bool\ntvk_count_bindings('):]
counted = counted[:counted.index('\n}\n') + 3]
fits = shader[shader.index('static bool\ntvk_counts_fit('):]
fits = fits[:fits.index('\n}\n') + 3]
program = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define MAX2(a, b) ((a) > (b) ? (a) : (b))
typedef int VkDescriptorType;
typedef struct { uint32_t binding; VkDescriptorType descriptorType; uint32_t descriptorCount; const void *pImmutableSamplers; } VkDescriptorSetLayoutBinding;
typedef struct { uint32_t bindingCount; const VkDescriptorSetLayoutBinding *pBindings; } VkDescriptorSetLayoutCreateInfo;
static bool tvk_descriptor_has_sampler(VkDescriptorType type) { return type == 1; }
""" + limits + r"""
struct tvk_shader {
    uint8_t constant_count, const_site_count, ssbo_count, ubo_count, tex_count, smp_count, img_count;
    struct { uint8_t in_nr, out_nr; } gfx;
};
""" + number + '\n' + counted + fits + r"""
static void test_binding_numbers_are_counted_and_the_huge_ones_refused(void) {
    VkDescriptorSetLayoutBinding b[2] = { { 3, 1, 2, "" }, { 100, 0, 1, 0 } };
    VkDescriptorSetLayoutCreateInfo info = { 2, b };
    uint32_t count, imm;
    assert(tvk_count_bindings(&info, &count, &imm) && count == 101 && imm == 2);
    b[1].binding = UINT32_MAX; /* one more than this is zero */
    assert(!tvk_count_bindings(&info, &count, &imm));
    b[1].binding = TVK_MAX_BINDING_NUMBER;
    assert(!tvk_count_bindings(&info, &count, &imm));
}
static void test_cached_counts_past_their_tables_are_refused(void) {
    struct tvk_shader sh = { 0 };
    assert(tvk_counts_fit(&sh));
#define PAST(field, limit) sh.field = limit; assert(tvk_counts_fit(&sh)); sh.field = limit + 1; \
    assert(!tvk_counts_fit(&sh)); sh.field = 0
    PAST(constant_count, TVK_MAX_UBOS);
    PAST(const_site_count, TVK_MAX_CONST_SITES);
    PAST(ssbo_count, TVK_MAX_SSBOS);
    PAST(ubo_count, TVK_MAX_UBOS);
    PAST(tex_count, TVK_MAX_TEXTURES);
    PAST(smp_count, TVK_MAX_TEXTURES);
    PAST(img_count, TVK_MAX_IMAGES);
    PAST(gfx.in_nr, TVK_MAX_VARYINGS);
    PAST(gfx.out_nr, TVK_MAX_VARYINGS);
}
int main(void) {
    test_binding_numbers_are_counted_and_the_huge_ones_refused();
    test_cached_counts_past_their_tables_are_refused();
    return 0;
}
"""
assert '!tvk_count_bindings(pCreateInfo, &binding_count, &imm_count)' in layout
read = shader[shader.index('\ntvk_read_shader('):]
assert read.index('blob_copy_bytes(') < read.index('!tvk_counts_fit(sh)') < read.index('tvk_alloc_code(dev, sh)')
assert 'sh->reloc_size < 16 ||' in read
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp, 'test.c').write_text(program, encoding='utf8')
    subprocess.run([cc, '-std=c11', '-D_CRT_SECURE_NO_WARNINGS', '-Wall', '-Werror', 'test.c', '-o', 'test.exe'],
                   cwd=tmp, check=True)
    subprocess.run([Path(tmp, 'test.exe')], check=True)
print('Binding numbers and cached shader counts stay inside their tables')
