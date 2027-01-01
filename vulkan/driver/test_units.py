"""A texture, sampler or image the stage has no unit for reads unit 0 and is reported (2027-01-01 review).

tvk_build_slots stops at the end of the unit tables without a word. The binding's number then pointed past the
table and was used as an index into it. A source check: the lowering needs NIR, which the host checks do not have.
"""
from pathlib import Path
import re

text = (Path(__file__).resolve().parent/'tvk_shader.c').read_text(encoding='utf8')
unit = text[text.index('static struct tvk_deref_unit\ntvk_deref_unit('):]
unit = re.sub(r'/\*.*?\*/', '', unit[:unit.index('\n}\n')], flags=re.S)
guard = unit.index('if (unit >= 0 && r.unit >= max) {')
body = unit[guard:unit.index('if (r.dyn)')]
assert 'tvk_report(' in body and 'r.unit = 0;' in body
assert unit.index('r.unit = unit < 0 ? 0 : unit + elem;') < guard
print('A binding past the unit tables reads unit 0 and is reported.')
