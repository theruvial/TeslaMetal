"""A query's values are read only after the kernel has finished copying them (2027-01-01 review).

The kernel copies results back with the availability word first. Requests run one at a time, so one non-blocking wait
between seeing that word and reading the values is enough. A source check: the function needs the Vulkan headers,
which the host checks do not have.
"""
from pathlib import Path
import re

text = (Path(__file__).resolve().parent/'tvk_query.c').read_text(encoding='utf8')
get = text[text.index('tvk_GetQueryPoolResults('):]
get = re.sub(r'/\*.*?\*/', '', get[:get.index('\n}\n')], flags=re.S)
barrier = get.index('(void)tvk_bo_wait(dev->fd, &pool->bo, false, true);')
assert get.index('result = VK_NOT_READY;') < barrier < get.index('*(const uint64_t *)(q + off[k])')
print('Query values are read after the copy-back has finished.')
