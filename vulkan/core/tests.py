"""Offline checks for the kext core. Nothing here touches the Mac.

Run: python tests.py
The DLL is loaded only in child processes, so a crash fails one test and the temp folder can go.
"""
import ctypes
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BIN = Path(__import__("os").environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
SEED, STEPS = 20261224, 60000
OK, INVALID, VERSION, NOENT, PERM, QUOTA, NOMEM, BUSY, DEVICE = range(9)


def tool(name, *args, cwd=None, capture=False):
    env = dict(os.environ, TMP=str(cwd or ROOT), TEMP=str(cwd or ROOT))
    done = subprocess.run([BIN / (name + ".exe"), *args], cwd=cwd, env=env, check=True,
                          capture_output=capture, text=capture)
    return done.stdout


def build(tmp, name, *extra):
    flags = ["-O2", "-ffreestanding", "-fno-builtin", "-Wall", "-Wextra", "-Werror", *extra]
    for source in ("tvk_core", "checks"):
        tool("clang", *flags, "-c", ROOT / (source + ".c"), "-o", f"{source}-{name}.obj", cwd=tmp)
    tool("lld-link", "/dll", "/noentry", "/nodefaultlib", f"/out:{name}.dll",
         f"tvk_core-{name}.obj", f"checks-{name}.obj", cwd=tmp)
    return Path(tmp) / (name + ".dll")


class Native(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(dir=ROOT)
        cls.dlls = [build(cls.tmp.name, "plain"),
                    build(cls.tmp.name, "ubsan", "-fsanitize=undefined", "-fsanitize-trap=all")]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def child(self, *args):
        done = subprocess.run([sys.executable, "-B", __file__, *map(str, args)], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    def test_every_native_check_holds_with_and_without_ubsan_traps(self):
        names = re.findall(r"^TEST (test_\w+)", (ROOT / "checks.c").read_text(), re.M)
        self.assertGreaterEqual(len(names), 20)
        for dll in self.dlls:
            for name in names:
                with self.subTest(name, build=dll.stem):
                    self.child("--check", dll, name)

    def test_random_traffic_matches_a_simple_reference_model(self):
        for dll in self.dlls:
            with self.subTest(dll.stem):
                self.child("--model", dll)

    def test_garbage_and_bit_flipped_requests_never_crash_or_leak(self):
        for dll in self.dlls:
            with self.subTest(dll.stem):
                self.child("--garbage", dll)


class Source(unittest.TestCase):
    def test_the_core_builds_for_monterey_and_needs_no_outside_symbol(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            tool("clang", "-O2", "-target", "x86_64-apple-macos12", "-mkernel", "-ffreestanding", "-fno-builtin",
                 "-Wall", "-Wextra", "-Werror", "-c", ROOT / "tvk_core.c", "-o", "mac.o", cwd=tmp)
            if not (BIN / "llvm-nm.exe").exists():
                why = "SKIPPED: outside symbols not checked, no llvm-nm.exe in CLANG_BIN"
                print(why, file=sys.stderr)
                self.skipTest(why)
            self.assertEqual(tool("llvm-nm", "-u", "mac.o", cwd=tmp, capture=True).strip(), "")

    def test_the_abi_header_also_compiles_as_cpp(self):
        tool("clang", "-fsyntax-only", "-x", "c++", "-std=c++17", "-ffreestanding", "-Wall", "-Werror",
             "-target", "x86_64-apple-macos12", ROOT / "tvk_core.h")

    def test_the_core_includes_no_system_or_kernel_header(self):
        for name in ("tvk_abi.h", "tvk_core.h", "tvk_core.c"):
            for header in re.findall(r'#include\s+[<"]([^>"]+)', (ROOT / name).read_text()):
                self.assertIn(header, {"stddef.h", "stdint.h", "tvk_abi.h", "tvk_core.h"})


# ---------------- child processes ----------------

class World:
    def __init__(self, path):
        d = self.d = ctypes.CDLL(str(path))
        d.w_ref.restype = ctypes.c_uint64
        d.w_completed.argtypes = [ctypes.c_uint64, ctypes.c_uint64]
        d.w_stopped.argtypes = d.w_unmapped.argtypes = [ctypes.c_uint64]
        self.inbuf = (ctypes.c_uint64 * 2600)()   # 8-byte aligned
        self.outbuf = (ctypes.c_uint64 * 16)()
        d.w_reset()

    def raw(self, client, data, out_size):
        ctypes.memmove(self.inbuf, data, len(data))
        status = self.d.w_request(ctypes.c_uint32(client), self.inbuf, len(data), self.outbuf, out_size)
        return status, bytes(self.outbuf)[:out_size]

    def request(self, client, op, body, out_size=0):
        head = struct.pack("<IHHII", 0x314B5654, 1, op, 16 + len(body), 0)
        return self.raw(client, head + body, out_size)


def submit_body(channel, buffers, pushes):
    data = struct.pack("<4I", channel, len(buffers), len(pushes), 0)
    data += b"".join(struct.pack("<II", *b) for b in buffers).ljust(1024 * 8, b"\0")
    data += b"".join(struct.pack("<IIQQ", i, 0, o, n) for i, o, n in pushes).ljust(512 * 24, b"\0")
    return data


class Model:
    """The rules restated as plainly as possible: dictionaries and sets, no slots or generations."""

    def __init__(self):
        self.clients = {}  # id -> dict
        self.buffers = []  # every allocation still held, open or not

    def new_client(self, ident):
        self.clients[ident] = dict(dead=False, handles={}, channels={}, seen=set())

    def busy_channels(self, c):
        return [ch for ch in c["channels"].values() if not ch["gone"]]

    def reap(self, ident):
        c = self.clients[ident]
        dying = any(ch["dying"] and not ch["gone"] for ch in c["channels"].values())
        def held(b):
            return b["owner"] == ident and (
                b["open"] or b["map"] or dying or
                any(not ch["gone"] and ch["done"] < seq for ch, seq in b["fences"]))
        self.buffers = [b for b in self.buffers if b["owner"] != ident or held(b)]

    def used(self, ident):
        return sum(b["size"] for b in self.buffers if b["owner"] == ident)

    def close(self, c, handle):
        b = c["handles"].pop(handle)
        b["open"] = False
        b["fences"] = [(ch, ch["sent"]) for ch in self.busy_channels(c)]
        if b["map"] == "allowed":
            b["map"] = None

    def stop(self, ch, immediately):
        ch["dying"] = True
        ch["gone"] = immediately


def model_run(path, seed=SEED, steps=STEPS):
    rng, w, m = random.Random(seed), World(path), Model()
    MB = 1 << 20
    ids, all_handles, all_channels, refs, mappings = [], [0, 1, 0xFFFFFFFF], [0, 1], [], []
    counts = {}

    def expect(step, what, got, want):
        assert got == want, f"seed {seed} step {step}: {what}: core {got}, model {want}"
        counts[(what, want)] = counts.get((what, want), 0) + 1

    def pick_handle(c):
        live = list(c["handles"])
        return rng.choice(live) if live and rng.random() < 0.85 else rng.choice(all_handles)

    def pick_channel(c):
        live = [h for h, ch in c["channels"].items() if not ch["dying"]]
        return rng.choice(live) if live and rng.random() < 0.85 else rng.choice(all_channels)

    for step in range(steps):
        alive = [i for i in ids if not m.clients[i]["dead"]]
        if not alive or rng.random() < 0.01:
            ident = w.d.w_open() & 0xFFFFFFFF
            held = {b["owner"] & 0xFFFF for b in m.buffers}
            taken = {i & 0xFFFF for i, c in m.clients.items()
                     if not c["dead"] or m.busy_channels(c)} | held
            expect(step, "open", ident != 0, len(taken) < 3)
            if ident:
                m.new_client(ident)
                ids.append(ident)
            else:  # every slot is taken: report a stopping channel as stopped, or nothing moves
                stuck = [(i, ch) for i, ch in refs if ch["dying"] and not ch["gone"]]
                if stuck:
                    owner, ch = rng.choice(stuck)
                    expect(step, "stopped", w.d.w_stopped(ch["ref"]), OK)
                    ch["gone"] = True
                    m.reap(owner)
            if ident or not alive:
                continue
        ident = rng.choice(alive) if rng.random() < 0.95 else rng.choice(ids)
        c = m.clients[ident]
        gone = NOENT if c["dead"] else None
        action = rng.choices(
            ["create", "close", "info", "map", "take", "unmap", "wait", "chan", "destroy", "submit",
             "complete", "stopped", "death"],
            [14, 8, 4, 6, 5, 4, 6, 4, 2, 22, 14, 3, 1])[0]

        if action == "create":
            size = rng.choice([0, 1, 4096, 4097, MB, 40 * MB, 64 * MB, 65 * MB, 2**64 - 1])
            domain = rng.choice([2, 4, 4, 0, 6])
            flags = rng.choice([0, 0, 0, 1, 2])
            rounded = (size + 4095) // 4096 * 4096
            if gone:
                want = gone
            elif flags > 1 or domain not in (2, 4) or not 0 < size <= 64 * MB:
                want = INVALID
            elif (sum(b["size"] for b in m.buffers if b["owner"] == ident and b["domain"] == domain)
                  + rounded > 128 * MB or len(c["handles"]) >= 16 or len(m.buffers) >= 64):
                want = QUOTA
            else:
                want = OK
            got, out = w.request(ident, 2, struct.pack("<QIIIIII", size, 4096, domain, 0, 0, flags, 0), 32)
            expect(step, action, got, want)
            if got == OK:
                handle = struct.unpack_from("<I", out)[0]
                assert handle not in c["seen"], f"seed {seed} step {step}: handle {handle:#x} reused"
                c["seen"].add(handle)
                all_handles.append(handle)
                c["handles"][handle] = dict(owner=ident, size=rounded, domain=domain, ro=flags & 1,
                                            open=True, map=None, fences=[], use=[], write=[])
                m.buffers.append(c["handles"][handle])

        elif action in ("close", "info"):
            h = pick_handle(c)
            want = gone or (OK if h in c["handles"] else NOENT)
            op, out_size = (4, 0) if action == "close" else (3, 32)
            got, out = w.request(ident, op, struct.pack("<II", h, 0), out_size)
            expect(step, action, got, want)
            if got == OK and action == "close":
                m.close(c, h)
                m.reap(ident)
            elif got == OK:
                assert struct.unpack_from("<IIQ", out)[2] == c["handles"][h]["size"]

        elif action == "map":
            h, access = pick_handle(c), rng.choice([0, 1, 2, 3, 3, 4])
            b = c["handles"].get(h)
            want = gone or (INVALID if access not in (1, 2, 3) else NOENT if not b else BUSY if b["map"] == "taken" else OK)
            got, _ = w.request(ident, 5, struct.pack("<II", h, access), 16)
            expect(step, action, got, want)
            if got == OK:
                b["map"] = "allowed"

        elif action == "take":
            h = pick_handle(c)
            b = c["handles"].get(h)
            want = gone or (NOENT if not b else OK if b["map"] == "allowed" else BUSY if b["map"] else PERM)
            ref = ctypes.c_uint64()
            got = w.d.w_take(ident, h, ctypes.byref(ref))
            expect(step, action, got, want)
            if got == OK:
                b["map"] = "taken"
                mappings.append((ref.value, b))

        elif action == "unmap" and mappings:
            ref, b = rng.choice(mappings)
            want = OK if b["map"] == "taken" and any(x is b for x in m.buffers) else NOENT
            got = w.d.w_unmapped(ref)
            expect(step, action, got, want)
            if got == OK:
                b["map"] = None
                m.reap(b["owner"])
                mappings.remove((ref, b))

        elif action == "wait":
            h, flags = pick_handle(c), rng.choice([0, 1, 2, 3, 4])
            b = c["handles"].get(h)
            if gone or flags > 3 or not b:
                want = gone or (INVALID if flags > 3 else NOENT)
            else:
                fences = b["use"] if flags & 1 else b["write"]
                want = BUSY if any(not ch["gone"] and ch["done"] < s for ch, s in fences) else OK
            got, _ = w.request(ident, 6, struct.pack("<IIQ", h, flags, 0))
            expect(step, action, got, want)

        elif action == "chan":
            want = gone or (QUOTA if len(m.busy_channels(c)) >= 2 or w.d.w_channels() == 64 else OK)
            if not gone and w.d.w_channels() == 64:
                want = DEVICE if len(m.busy_channels(c)) < 2 else QUOTA
            body = struct.pack("<II", 0, 0) + bytes(64)
            got, out = w.request(ident, 7, body, 8)
            expect(step, action, got, want)
            if got == OK:
                h = struct.unpack_from("<I", out)[0]
                ch = dict(sent=0, done=0, dying=False, gone=False, ref=w.d.w_ref(w.d.w_channels() - 1))
                assert h not in c["channels"], "channel handle reused"
                c["channels"][h] = ch
                all_channels.append(h)
                refs.append((ident, ch))
            elif got == DEVICE:  # the fake ran out of channel records: start over
                w.d.w_reset()
                m = Model()
                ids, all_handles, all_channels, refs, mappings = [], [0, 1, 0xFFFFFFFF], [0, 1], [], []

        elif action == "destroy":
            h = pick_channel(c)
            ch = c["channels"].get(h)
            want = gone or (OK if ch and not ch["dying"] else NOENT)
            now = rng.random() < 0.6
            w.d.w_stop_result(int(now))
            got, _ = w.request(ident, 8, struct.pack("<II", h, 0))
            expect(step, action, got, want)
            if got == OK:
                m.stop(ch, now)
                m.reap(ident)

        elif action == "submit":
            h = pick_channel(c)
            ch = c["channels"].get(h)
            listed = [(pick_handle(c), rng.choice([1, 1, 1, 2, 3, 3, 0, 4] if rng.random() < 0.2 else [1, 3]))
                      for _ in range(rng.choice([1, 1, 2, 3]))]
            if rng.random() < 0.9:
                listed = list(dict(listed).items())
            pushes = [(rng.randrange(len(listed) + (rng.random() < 0.05)),
                       rng.choice([0, 0, 4, 4092, 4096, 2**64 - 4]), rng.choice([4, 4, 16, 4096, 0, 6]))
                      for _ in range(rng.choice([1, 2]))]
            want = OK
            if gone:
                want = gone
            elif not ch or ch["dying"]:
                want = NOENT
            elif ch["sent"] - ch["done"] >= 4:
                want = QUOTA
            else:
                seen = set()
                for handle, access in listed:
                    b = c["handles"].get(handle)
                    want = (INVALID if access not in (1, 2, 3) else NOENT if not b else
                            INVALID if handle in seen else PERM if access & 2 and b["ro"] else OK)
                    seen.add(handle)
                    if want:
                        break
                for index, offset, length in pushes if not want else []:
                    if index >= len(listed) or not length or length % 4 or offset % 4:
                        want = INVALID
                    elif offset + length > c["handles"][listed[index][0]]["size"]:
                        want = INVALID
                    elif not listed[index][1] & 1:
                        want = PERM
                    if want:
                        break
            got, out = w.request(ident, 9, submit_body(h, listed, pushes), 8)
            expect(step, action, got, want)
            if got == OK:
                ch["sent"] += 1
                seq = struct.unpack("<Q", out)[0]
                # Sequences continue across channels that share a slot; learn the offset once.
                base = ch.setdefault("base", seq - ch["sent"])
                assert seq == base + ch["sent"], "sequence skipped"
                for handle, access in listed:
                    c["handles"][handle]["use"].append((ch, ch["sent"]))
                    if access & 2:
                        c["handles"][handle]["write"].append((ch, ch["sent"]))

        elif action == "complete":
            pending = [(i, ch) for i, ch in refs if not ch["gone"] and ch["done"] < ch["sent"]]
            if pending:
                owner, ch = rng.choice(pending)
                done = rng.randint(ch["done"] + 1, ch["sent"])
                got = w.d.w_completed(ch["ref"], ch["base"] + done)
                expect(step, action, got, OK)
                ch["done"] = done
                m.reap(owner)

        elif action == "stopped" and refs:
            owner, ch = rng.choice(refs)
            want = NOENT if ch["gone"] else OK if ch["dying"] else INVALID
            got = w.d.w_stopped(ch["ref"])
            expect(step, action, got, want)
            if got == OK:
                ch["gone"] = True
                m.reap(owner)

        elif action == "death":
            now = rng.random() < 0.5
            w.d.w_stop_result(int(now))
            got = w.d.w_death(ident)
            expect(step, action, got, gone or OK)
            if got == OK:
                c["dead"] = True
                for b in m.buffers:
                    if b["owner"] == ident:
                        b["map"] = None
                for h in list(c["handles"]):
                    m.close(c, h)
                for ch in c["channels"].values():
                    if not ch["dying"]:
                        m.stop(ch, now)
                m.reap(ident)

        expect(step, "live allocations", w.d.w_live(), len(m.buffers))
        assert w.d.w_bad_releases() == 0

    # A model run that never reaches a rule proves nothing about it.
    if os.environ.get("TVK_COUNTS"):
        print(sorted(counts.items()))
    for what in ("create", "close", "map", "take", "unmap", "wait", "chan", "destroy", "submit", "stopped"):
        assert counts.get((what, OK), 0) >= 20, f"{what} succeeded only {counts.get((what, OK), 0)} times"
    assert counts.get(("wait", BUSY), 0) >= 20 and counts.get(("create", QUOTA), 0) >= 20


def garbage_run(path, seed=SEED, steps=20000):
    rng, w = random.Random(seed), World(path)
    sizes = {1: (16, 64), 2: (48, 32), 3: (24, 32), 4: (24, 0), 5: (24, 16), 6: (32, 0),
             7: (88, 8), 8: (24, 0), 9: (20512, 8)}
    def fresh():
        w.d.w_reset()
        client = w.d.w_open()
        handle = struct.unpack_from("<I", w.request(client, 2, struct.pack("<QIIIIII", 4096, 4096, 4, 0, 0, 0, 0), 32)[1])[0]
        channel = struct.unpack_from("<I", w.request(client, 7, bytes(72), 8)[1])[0]
        return client, handle, channel

    accepted = 0
    for step in range(steps):
        if step % 20 == 0:  # so quotas and closed handles do not hide everything else
            client, handle, channel = fresh()
        op = rng.randrange(1, 10)
        size, out = sizes[op]
        good = {2: struct.pack("<QIIIIII", 4096, 4096, 4, 0, 0, 0, 0), 7: bytes(72)}
        if op == 9:
            good[9] = submit_body(channel, [(handle, 1)], [(0, 0, 16)])
        body = good.get(op, struct.pack("<II", handle, rng.choice([0, 1])).ljust(size - 16, b"\0"))
        data = bytearray(struct.pack("<IHHII", 0x314B5654, 1, op, size, 0) + body)
        kind = rng.random()
        if kind < 0.6:
            for _ in range(rng.choice([1, 1, 2, 8])):
                at = rng.randrange(0 if rng.random() < 0.2 else 16, min(len(data), 128))
                data[at] ^= 1 << rng.randrange(8)
        elif kind < 0.8:
            data[16:] = rng.randbytes(len(data) - 16)
        elif kind < 0.9:
            data = bytearray(rng.randbytes(rng.choice([0, 1, 15, 16, size, 100])))
        status, reply = w.raw(client, bytes(data), out)
        assert 0 <= status <= DEVICE, f"step {step}: status {status}"
        assert status == OK or reply == bytes(out), f"step {step}: a refusal leaked a reply"
        accepted += status == OK
    assert accepted > 1000, f"only {accepted} accepted"
    w.d.w_death(client)
    assert w.d.w_live() == 0 and w.d.w_bad_releases() == 0


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "--check":
        line = getattr(ctypes.CDLL(sys.argv[2]), sys.argv[3])()
        if line:
            print(f"checks.c line {line}")
        sys.exit(1 if line else 0)
    elif len(sys.argv) > 2 and sys.argv[1] == "--model":
        model_run(sys.argv[2])
    elif len(sys.argv) > 2 and sys.argv[1] == "--garbage":
        garbage_run(sys.argv[2])
    else:
        sys.dont_write_bytecode = True
        unittest.main(verbosity=2)
