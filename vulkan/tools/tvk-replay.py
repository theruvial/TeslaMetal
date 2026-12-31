#!/usr/bin/env python3
"""Repeat the display part of the wake on the test Mac, one variant per call (see kext/Replay.h).

Run over SSH, after a sleep, on a Mac started with tvkwake=1:  sudo python3 tvk-replay.py --reset --route port
Read what it did:  sudo log show --last 2m --predicate 'eventMessage CONTAINS "TVKGPU wake:"'
No user client is opened, so it also works with screen sharing on.
"""
import argparse
import ctypes
import sys

ROUTES = {"all": 0, "port": 1, "buffer": 2}


def encode(inst=None, table=0, route="all", reset=False, script=False):
    inst = 0xffffffff if inst is None else inst
    if not 0 <= inst <= 0xffffffff or not 0 <= table <= 5:
        raise ValueError("inst is 32 bits, table 0 to 5")
    return inst | table << 32 | ROUTES[route] << 40 | int(reset) << 42 | int(script) << 43


def send(number):
    iokit = ctypes.CDLL("/System/Library/Frameworks/IOKit.framework/IOKit")
    cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    iokit.IOServiceMatching.restype = ctypes.c_void_p
    iokit.IOServiceMatching.argtypes = [ctypes.c_char_p]
    iokit.IOServiceGetMatchingService.restype = ctypes.c_uint
    iokit.IOServiceGetMatchingService.argtypes = [ctypes.c_uint, ctypes.c_void_p]
    iokit.IORegistryEntrySetCFProperty.argtypes = [ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p]
    cf.CFStringCreateWithCString.restype = ctypes.c_void_p
    cf.CFStringCreateWithCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
    cf.CFNumberCreate.restype = ctypes.c_void_p
    cf.CFNumberCreate.argtypes = [ctypes.c_void_p, ctypes.c_long, ctypes.c_void_p]
    service = iokit.IOServiceGetMatchingService(0, iokit.IOServiceMatching(b"TVKGPU"))
    if not service:
        raise SystemExit("TVKGPU is not loaded")
    name = cf.CFStringCreateWithCString(None, b"TVKReplayWake", 0x08000100)  # UTF-8
    value = ctypes.c_int64(number)
    boxed = cf.CFNumberCreate(None, 4, ctypes.byref(value))  # kCFNumberSInt64Type
    # IORegistryEntrySetCFProperty hands the kernel a dictionary with this one key.
    return iokit.IORegistryEntrySetCFProperty(service, name, boxed) & 0xffffffff


def main(argv=None):
    p = argparse.ArgumentParser(description="Repeat the display part of the wake.")
    p.add_argument("--inst", type=lambda s: int(s, 0), help="value for 0x610010 (default: the driver's own table)")
    p.add_argument("--table", type=int, default=0, help="memory object in our table: 0 each in turn, 1 1e89003d, "
                   "2 1e99003d, 3 1c09003d, 4 1c19003d, 5 0009003d (plain rows)")
    p.add_argument("--route", choices=ROUTES, default="all", help="command port, list buffer, or every way")
    p.add_argument("--reset", action="store_true", help="reset the display engine first")
    p.add_argument("--script", action="store_true", help="run the panel's first script")
    a = p.parse_args(argv)
    result = send(encode(a.inst, a.table, a.route, a.reset, a.script))
    meanings = {0: "the engine took the list and attached the panel", 0xe00002ca: "refused or not lit, see the log",
                0xe00002d8: "not now: needs tvkwake=1, a wake from a real sleep and an idle chip",
                0xe00002c1: "root only", 0xe00002c2: "bad argument", 0xe00002c7: "this kext has no replay"}
    print("0x%08x: %s" % (result, meanings.get(result, "unexpected")))
    return 0 if result == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
