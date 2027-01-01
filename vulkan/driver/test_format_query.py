"""An image format query for a format the driver does not have must stop before the format's entry is read.

With VK_IMAGE_CREATE_EXTENDED_USAGE_BIT the compatible formats gave an unknown format features of its own, the early
return was skipped, and f->flags was read through NULL (2027-01-01 review). A source check: the function needs the
Vulkan headers and Mesa's format tables to compile, which the host checks do not have.
"""
from pathlib import Path
import re

text = (Path(__file__).resolve().parent/'tvk_format.c').read_text(encoding='utf8')
query = text[text.index('tvk_GetPhysicalDeviceImageFormatProperties2('):]
query = re.sub(r'/\*.*?\*/', '', query[:query.index('\n}\n')], flags=re.S)
refusal = query.index('if (!f || !feat ||')
assert 'return VK_ERROR_FORMAT_NOT_SUPPORTED' in query[refusal:refusal + 200]
first_read = query.index('f->')
assert refusal < first_read, 'the format entry is read before the unknown format is refused'
print('Format query refuses an unknown format before reading its entry.')
