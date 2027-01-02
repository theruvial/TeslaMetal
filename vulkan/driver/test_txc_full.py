"""A full sampler table, and a ninth border colour variant, are reported (review 2027-01-02).

4000 samplers are advertised and the table holds 2048; a sampler keeps 8 border variants. Neither limit changes
here. A source check: the functions need the Vulkan headers and Mesa's runtime to compile.
"""
from pathlib import Path

text = (Path(__file__).resolve().parent/'tvk_image.c').read_text(encoding='utf8')


def body(name):
    part = text[text.index('\n' + name + '('):]
    return part[:part.index('\n}\n')]


alloc = body('tvk_txc_alloc')
full = alloc[alloc.index('if (!id) {'):]
assert '__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 4' in full and 'tvk_report(' in full
assert alloc.index('simple_mtx_unlock(&dev->txc_lock);') < alloc.index('tvk_report(')
variant = body('tvk_sampler_tsc_borde')
assert variant.count('ninth = true;') == 1
tail = variant[variant.rindex('simple_mtx_unlock(&dev->txc_lock);'):]
assert '__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 4' in tail and 'tvk_report(' in tail
print('A full texture or sampler table and a ninth border variant are reported.')
