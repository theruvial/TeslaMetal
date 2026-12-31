"""Decide whether an object from an earlier build is still right (2026-12-30).

Every build on the test Mac recompiled all of about 450 files although a version changes a handful.
File times can't tell: sources arrive through `tar xzmf`, which stamps all of them "now".
So each object gets a .key file with the contents hash of everything it was made from.
Anything missing, unreadable or unclear means: compile again.

Later the same day: the names of all files were part of every key, so one new test file
(driver/checks/cond_count.c) rebuilt all 448. A new file can only take the place of one that an
object used if it has the same file name, so each key now lists just those.
"""
import hashlib
import json
import re
from pathlib import Path


def dependencies(text):
    """Paths in a clang -MD file with one target."""
    text = text.replace('\\\r\n', ' ').replace('\\\n', ' ')
    found = re.match(r'\s*\S+\.o:\s(.*)', text, re.S)
    if not found:
        raise ValueError('not a dependency file')
    names = re.split(r'(?<!\\)\s+', found[1].strip())
    return [n.replace('\\ ', ' ').replace('\\#', '#').replace('$$', '$') for n in names if n]


def base(path):
    """File name as macOS compares it: without case. Windows paths too, for the PC check."""
    return re.split(r'[\\/]', str(path))[-1].lower()


class Reuse:
    def __init__(self, toolchain, roots):
        self.toolchain = toolchain
        self.seen = {}
        self.names = {}
        for p in sorted(p.as_posix() for r in roots for p in Path(r).rglob('*') if p.is_file()):
            self.names.setdefault(base(p), []).append(p)

    def rivals(self, files):
        """Every file in the tree that shares a name with a used one: an added one may win the search."""
        return {n: self.names.get(n, []) for n in sorted({base(f) for f in files})}

    def digest(self, path):
        path = str(path)
        if path not in self.seen:
            self.seen[path] = hashlib.sha256(Path(path).read_bytes()).hexdigest()
        return self.seen[path]

    def command(self, cmd):
        return hashlib.sha256(json.dumps([self.toolchain, [str(c) for c in cmd]]).encode()).hexdigest()

    def current(self, obj, cmd):
        try:
            key = json.loads(obj.with_suffix('.key').read_text())
            return (key['command'] == self.command(cmd) and bool(key['files'])
                    and key['object'] == hashlib.sha256(obj.read_bytes()).hexdigest()
                    and key['rivals'] == self.rivals(key['files'])
                    and all(self.digest(p) == h for p, h in key['files'].items()))
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            return False

    def record(self, obj, cmd):
        files = dependencies(obj.with_suffix('.d').read_text())
        key = dict(command=self.command(cmd), files={p: self.digest(p) for p in files},
                   rivals=self.rivals(files),
                   object=hashlib.sha256(obj.read_bytes()).hexdigest())
        part = obj.with_suffix('.part')
        part.write_text(json.dumps(key))
        part.replace(obj.with_suffix('.key'))
