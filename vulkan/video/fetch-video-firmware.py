#!/usr/bin/env python3
"""Fetch the video decoder firmware for the GeForce 320M (MCP89) from NVIDIA's own driver.

Why a script: the firmware is NVIDIA's and is not ours to ship (2026-12-31). Each user runs
this for themselves; the files stay on their machine and never go into a repository.

The method is nouveau's (https://nouveau.freedesktop.org/VideoAcceleration.html): take driver
325.15 from NVIDIA and run envytools' extract_firmware.py on it. NVIDIA's installer is never run,
only the two files the extractor reads are unpacked. Both downloads are pinned by SHA-256.

Usage:  python3 fetch-video-firmware.py --out FOLDER [--cache FOLDER] [--yes]
"""
import argparse
import hashlib
import io
import os
import runpy
import shutil
import sys
import tarfile
import tempfile
import urllib.request

LICENCE = "https://www.nvidia.com/content/DriverDownload-March2009/licence.php?lang=us"

VERSION = "325.15"
RUN_NAME = "NVIDIA-Linux-x86-%s.run" % VERSION
RUN_URL = "https://us.download.nvidia.com/XFree86/Linux-x86/%s/%s" % (VERSION, RUN_NAME)
# NVIDIA publishes no checksum for this file; this is the hash of our own HTTPS download.
RUN_SHA256 = "3d790e4bfed24641f7cc76879144ab5d52b12271012ba381b0d33aa1a2e08775"

COMMIT = "a0b9f9be0efad90cc84b8b2eaf587c3d7d350ea9"
EXTRACT_URL = "https://raw.githubusercontent.com/envytools/firmware/%s/extract_firmware.py" % COMMIT
EXTRACT_SHA256 = "b684b37b69a78f58fb3a6cf73684698a65927e701adedbae736ddbb0d1768ea7"

# Everything Mesa and nouveau load on this chip; the extractor makes much more, which is dropped.
WANTED = (
    "nvaf_fuc084", "nvaf_fuc085", "nvaf_fuc086",           # engine firmware: MSVLD, MSPDEC, MSPPP
    "vuc-h264-0", "vuc-mpeg12-0", "vuc-mpeg4-0", "vuc-mpeg4-1",  # per codec
    "vuc-vc1-0", "vuc-vc1-1", "vuc-vc1-2",
)
MEMBERS = ("kernel/nv-kernel.o", "libnvcuvid.so." + VERSION)
XZ_MAGIC = b"\xfd7zXZ\x00"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fetch(url, path, wanted):
    """Download url to path unless a file with the pinned hash is already there."""
    if os.path.exists(path) and sha256(path) == wanted:
        return
    print("downloading", url)
    part = path + ".part"
    with urllib.request.urlopen(url, timeout=60) as r, open(part, "wb") as f:
        shutil.copyfileobj(r, f)
    got = sha256(part)
    if got != wanted:
        os.remove(part)
        sys.exit("%s: SHA-256 is %s, expected %s. Nothing was extracted." % (url, got, wanted))
    os.replace(part, path)


def unpack(run_path, root):
    """Pull the two input files out of the self-extracting archive without executing it."""
    with open(run_path, "rb") as f:
        # The header script says which line the archive starts on ("skip=1104"). Searching for
        # the xz magic instead finds the small xz unpacker embedded before it.
        skip = 0
        while True:
            line = f.readline()
            if not line:
                sys.exit("no skip= line in the header of " + run_path)
            if line.startswith(b"skip="):
                skip = int(line[5:])
                break
        f.seek(0)
        for _ in range(skip - 1):
            f.readline()
        if f.read(len(XZ_MAGIC)) != XZ_MAGIC:
            sys.exit("no xz archive at line %d of %s" % (skip, run_path))
        f.seek(-len(XZ_MAGIC), io.SEEK_CUR)
        found = set()
        with tarfile.open(fileobj=f, mode="r|xz") as tar:
            for member in tar:
                name = member.name[2:] if member.name.startswith("./") else member.name
                if name in MEMBERS and member.isfile():
                    target = os.path.join(root, *name.split("/"))
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    with tar.extractfile(member) as src, open(target, "wb") as dst:
                        shutil.copyfileobj(src, dst)
                    found.add(name)
    missing = set(MEMBERS) - found
    if missing:
        sys.exit("missing from the driver: " + ", ".join(sorted(missing)))


def run_extractor(script, work):
    """Run envytools' script in work. It makes symlinks, which Windows refuses; copy instead."""
    old_cwd, old_link, old_argv = os.getcwd(), os.symlink, sys.argv
    try:
        os.chdir(work)
        os.symlink = lambda src, dst, *a, **k: shutil.copyfile(src, dst)
        sys.argv = [script]
        names = runpy.run_path(script, run_name="__main__")
        # It leaves its inputs mapped, and Windows then cannot delete the temporary folder.
        for key in ("kernel", "user", "kernel_f", "user_f"):
            names[key].close()
    finally:
        os.chdir(old_cwd)
        os.symlink, sys.argv = old_link, old_argv


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", required=True, help="local folder for the firmware")
    ap.add_argument("--cache", help="keep the downloads here (default: a temporary folder)")
    ap.add_argument("--yes", action="store_true", help="do not ask before downloading")
    args = ap.parse_args()

    print("This takes firmware out of NVIDIA's Linux driver. NVIDIA's licence applies to it:")
    print("  " + LICENCE)
    print("It is written for NVIDIA's Linux driver. Do not share or commit the files.")
    if not args.yes and input("Download from NVIDIA? [y/N] ").strip().lower() != "y":
        sys.exit("stopped, nothing downloaded")

    with tempfile.TemporaryDirectory() as tmp:
        cache = args.cache or tmp
        os.makedirs(cache, exist_ok=True)
        run_path = os.path.join(cache, RUN_NAME)
        script = os.path.abspath(os.path.join(cache, "extract_firmware.py"))
        fetch(RUN_URL, run_path, RUN_SHA256)
        fetch(EXTRACT_URL, script, EXTRACT_SHA256)

        work = os.path.join(tmp, "work")
        unpack(run_path, os.path.join(work, "NVIDIA-Linux-x86-" + VERSION))
        run_extractor(script, work)

        missing = [n for n in WANTED if not os.path.isfile(os.path.join(work, n))]
        if missing:
            sys.exit("the extractor did not produce: " + ", ".join(missing))
        os.makedirs(args.out, exist_ok=True)
        with open(os.path.join(args.out, ".gitignore"), "w", newline="\n") as f:
            f.write("*\n")  # in case the folder ever sits inside a repository
        for name in WANTED:
            shutil.copyfile(os.path.join(work, name), os.path.join(args.out, name))
            print("%-14s %7d bytes  %s" % (name, os.path.getsize(os.path.join(args.out, name)),
                                           sha256(os.path.join(args.out, name))[:16]))


if __name__ == "__main__":
    main()
