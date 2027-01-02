"""A 16 byte texel format is not offered, and not created, wider than 4096 (review 2027-01-02).

A row of such an image wider than that passes 64 KiB. The storage image descriptor packs pitch - 1 into the low 16
bits of its limit word (tvk_storage_info), and the copy engine packs x * bytes into the low 16 bits of its position
word (tvk_m2mf_rect): both spill into the neighbouring field. A source check: the functions need the Vulkan headers
and Mesa's format tables to compile, which the host checks do not have.
"""
from pathlib import Path

here = Path(__file__).resolve().parent


def body(file, name):
    text = (here/file).read_text(encoding='utf8')
    text = text[text.index('\n' + name + '('):]
    return text[:text.index('\n}\n')]


query = body('tvk_format.c', 'tvk_GetPhysicalDeviceImageFormatProperties2')
limit = query.index('if (f->bpp == 16 && !f->blk) {')
assert 'ext.width = MIN2(ext.width, 4096);' in query[limit:] and 'ext.height = MIN2(ext.height, 4096);' in query[limit:]
assert limit < query.index('.maxExtent = ext,'), 'the limit comes after the extent is reported'
create = body('tvk_image.c', 'tvk_CreateImage')
refusal = create.index('(fmt->bpp == 16 && !fmt->blk && pCreateInfo->extent.width > 4096)')
assert refusal < create.index('return vk_error(dev, VK_ERROR_FORMAT_NOT_SUPPORTED);')
assert refusal < create.index('vk_image_create(')
print('16 byte formats are limited to 4096 texels across.')
