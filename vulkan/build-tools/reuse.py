"""Decide whether an object from an earlier build is still right (2026-12-30).

Every build on the test Mac recompiled all of about 450 files although a version changes a handful.
File times can't tell: sources arrive through `tar xzmf`, which stamps all of them "now".
So each object gets a .key file with the contents hash of everything it was made from.
Anything missing, unreadable or unclear means: compile again.
"""
import hashlib
import json
import re
from pathlib import Path

HEADERS = {'.h', '.hpp', '.inc', '.def', '.c', '.cpp', '.m'}  # Mesa includes .c files too


def dependencies(text):
    """Paths in a clang -MMD file with one target."""
    text = text.replace('\\\r\n', ' ').replace('\\\n', ' ')
    found = re.match(r'\s*\S+\.o:\s(.*)', text, re.S)
    if not found:
        raise ValueError('not a dependency file')
    names = re.split(r'(?<!\\)\s+', found[1].strip())
    return [n.replace('\\ ', ' ').replace('\\#', '#').replace('$$', '$') for n in names if n]


def layout(roots):
    """Hash of file names only: an added header can win over one already recorded."""
    names = sorted(p.as_posix() for r in roots for p in Path(r).rglob('*') if p.suffix in HEADERS)
    return hashlib.sha256('\n'.join(names).encode()).hexdigest()


class Reuse:
    def __init__(self, toolchain, roots):
        self.common = [toolchain, layout(roots)]
        self.seen = {}

    def digest(self, path):
        path = str(path)
        if path not in self.seen:
            self.seen[path] = hashlib.sha256(Path(path).read_bytes()).hexdigest()
        return self.seen[path]

    def command(self, cmd):
        return hashlib.sha256(json.dumps([self.common, [str(c) for c in cmd]]).encode()).hexdigest()

    def current(self, obj, cmd):
        try:
            key = json.loads(obj.with_suffix('.key').read_text())
            return (key['command'] == self.command(cmd) and bool(key['files'])
                    and key['object'] == hashlib.sha256(obj.read_bytes()).hexdigest()
                    and all(self.digest(p) == h for p, h in key['files'].items()))
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            return False

    def record(self, obj, cmd):
        files = dependencies(obj.with_suffix('.d').read_text())
        key = dict(command=self.command(cmd), files={p: self.digest(p) for p in files},
                   object=hashlib.sha256(obj.read_bytes()).hexdigest())
        part = obj.with_suffix('.part')
        part.write_text(json.dumps(key))
        part.replace(obj.with_suffix('.key'))
