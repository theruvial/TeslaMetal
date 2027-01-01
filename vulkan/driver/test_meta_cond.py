"""Blits and resolves drawn with shaders are not subject to conditional rendering (2027-01-01 review).

They go through tvk_meta_begin and tvk_meta_end, which must pause the condition and put it back, as the image
clears do. A source check: the meta code needs Mesa's runtime, which the host checks do not have.
"""
from pathlib import Path

text = (Path(__file__).resolve().parent/'tvk_meta.c').read_text(encoding='utf8')
begin = text[text.index('static void\ntvk_meta_begin('):text.index('static void\ntvk_meta_end(')]
end = text[text.index('static void\ntvk_meta_end('):text.index('void\ntvk_meta_blit(')]
assert 'tvk_cond_pausa(cmd, true);' in begin and 'tvk_cond_pausa(cmd, false);' in end
for name, call in (('tvk_meta_blit(', 'vk_meta_blit_image2('), ('tvk_meta_resolve(', 'vk_meta_resolve_image2(')):
    body = text[text.index('void\n' + name):]
    body = body[:body.index('\n}\n')]
    assert body.index('tvk_meta_begin(cmd, s);') < body.index(call) < body.index('tvk_meta_end(cmd, s);')
# The chip copies the condition's value into an upload buffer and the CPU reads it back for indirect commands. Listed
# as read only, that buffer is not copied back to the CPU.
text = (Path(__file__).resolve().parent/'tvk_cmd_buffer.c').read_text(encoding='utf8')
body = text[text.index('tvk_CmdBeginConditionalRenderingEXT('):]
body = body[:body.index('\n}\n')]
assert body.index('tvk_cmd_upload(') < body.index('tvk_cmd_ref_bo(cmd, bo, true);') < body.index('tvk_cmd_m2mf_copy(')
print('Meta blits and resolves pause conditional rendering.')
