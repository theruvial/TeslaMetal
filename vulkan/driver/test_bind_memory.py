"""Binding an image with no memory handle (a swapchain's memory) is refused before the memory is read.

The handle is NULL with VkBindImageMemorySwapchainInfoKHR, and mem->bo.offset was read through it (2027-01-01
review). A source check: the function needs the Vulkan runtime headers, which the host checks do not have.
"""
from pathlib import Path
import re

text = (Path(__file__).resolve().parent/'tvk_image.c').read_text(encoding='utf8')
bind = text[text.index('tvk_BindImageMemory2('):]
bind = re.sub(r'/\*.*?\*/', '', bind[:bind.index('\n}\n')], flags=re.S)
refusal = bind.index('if (!mem) {')
assert 'continue;' in bind[refusal:bind.index('img->mem = mem;')], 'a refused bind must not go on to read the memory'
assert refusal < bind.index('mem->'), 'the memory is read before the missing handle is refused'
assert 'return result;' in bind
print('A bind without a memory handle is refused before the memory is read.')
