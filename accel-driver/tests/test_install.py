"""Run disposable copies under Git Bash. Production has no test paths or test switch."""
import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BASH = "C:/Program Files/Git/bin/bash.exe"
FAKES = r'''
uname() { case "$1" in -s) echo Darwin;; -m) echo x86_64;; -r) echo 21.6.0;; esac; }
sysctl() { echo MacBook7,1; }
sw_vers() { if [[ $1 == -buildVersion ]]; then echo 21H1320; else echo 12.7.6; fi; }
nvram() { echo '%03%0a%00%00'; }
fakeplist() {
    case "$2" in
        *Identifier) sed -n 1p "$3";;
        *Version) sed -n 2p "$3";;
        *Executable) sed -n 3p "$3";;
        *) return 1;;
    esac
}
ditto() { cp -R "$1" "$2"; }
chown() { :; }
chmod() { :; }
codesign() { :; }
sync() { [[ $fault != sync || -f synced ]] || { touch synced; return 1; }; }
mv() {
    if [[ $fault == move && $1 == */stage/TVKAccel.kext ]]; then return 1; fi
    command mv "$@"
}
kmutil() {
    echo "$*" >>calls
    case "$1" in
        create)
            [[ $fault != create ]] || return 1
            while [[ $# -gt 1 && $1 != -A ]]; do shift; done
            [[ $1 == -A ]] || return 1
            echo new > "$2";;
        inspect)
            if [[ $fault != missing ]]; then echo 'org.thea.TVKGPU 1.3.3'; fi
            if [[ $fault == wrong ]]; then echo 'org.thea.TVKAccel 1.0.00'
            elif [[ $action == install || $fault == stale ]]; then echo 'org.thea.TVKAccel 1.0.0'; fi
            if [[ $fault == duplicate ]]; then echo 'org.thea.TVKAccel 1.0.0'; fi
            if [[ ${screen:-} == 1 && ! ( $fault == dropped && $3 == */new.kc ) ]]; then echo 'org.thea.TVKScreen 0.1.0'; fi
            if [[ $fault == inspect ]]; then return 1; fi;;
        *) return 1;;
    esac
}
'''


class Installer(unittest.TestCase):
    def test_shell_sources_parse_with_unix_line_endings(self):
        for path in ROOT.glob("*.sh"):
            self.assertNotIn(b"\r", path.read_bytes())
            subprocess.run([BASH, "-n", path.name], cwd=ROOT, check=True)

    def test_every_bare_check_stops_its_script_on_the_bash_that_macos_ships(self):
        # bash 3.2 goes on after a failed [[ ]] or (( )), even with set -e (gap review, item 6).
        bare = re.compile(r"^\s*(\[\[ .*\]\]|\(\( .*\)\))\s*(#.*)?$")
        found = []
        for path in ROOT.parent.rglob("*.sh"):
            before = ""
            for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                if bare.match(line) and not before.rstrip().endswith(("&&", "||", "\\", "|")):
                    found.append(f"{path.name}:{number}")
                before = line
        self.assertEqual(found, [])

    def exercise(self, action="install", old=False, fault="", apply=True, screen=False):
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            d = Path(tmp)
            script = (ROOT/"collection.sh").read_text().replace("lib=/Library", 'lib="$PWD/lib"')
            script = script.replace("/System/Library", "$PWD/system").replace("$EUID", "0")
            script = script.replace("/usr/libexec/PlistBuddy", "fakeplist")
            self.assertNotIn("/Library", script)
            (d/"collection.sh").write_bytes((FAKES+script).encode())
            (d/(action+".sh")).write_bytes((ROOT/(action+".sh")).read_bytes())
            kc = d/"lib/KernelCollections/AuxiliaryKernelExtensions.kc"
            kc.parent.mkdir(parents=True)
            kc.write_bytes(b"old")
            def bundle(path, name, payload):
                ident = name + (".Device" if name.endswith("Metal") else "")
                version = "1.3.3" if name == "TVKGPU" else "1.0.0"
                exe = path/"Contents/MacOS"/name
                exe.parent.mkdir(parents=True)
                exe.write_bytes(payload)
                (path/"Contents/Info.plist").write_bytes(f"org.thea.{ident}\n{version}\n{name}\n".encode())
                return exe
            gpu = bundle(d/"lib/Extensions/TVKGPU.kext","TVKGPU",b"gpu")
            (d/"lib/GPUBundles").mkdir(exist_ok=True)
            targets = []
            for rel, name in [("Extensions/TVKAccel.kext","TVKAccel"),("GPUBundles/TVKAccelMetal.bundle","TVKAccelMetal")]:
                dst = d/"lib"/rel
                if old:
                    bundle(dst, name, b"old")
                bundle(d/"build"/dst.name, name, b"new")
                targets.append((dst,name))
            (d/"build/complete").touch()
            result = subprocess.run([BASH, action+".sh"]+(["--apply"] if apply else []),
                                    cwd=d, env=dict(os.environ, fault=fault, screen="1" if screen else "", TEMP=tmp, TMP=tmp),
                                    text=True, capture_output=True)
            msg = fault + result.stdout + result.stderr
            self.assertEqual(result.returncode == 0, not fault, msg)
            changed = apply and not fault
            self.assertEqual(kc.read_bytes().strip(), b"new" if changed else b"old", msg)
            self.assertEqual(gpu.read_bytes(), b"gpu")
            for dst,name in targets:
                self.assertEqual(dst.exists(), action=="install" if changed else old, msg)
                if dst.exists():
                    self.assertEqual((dst/"Contents/MacOS"/name).read_bytes(), b"new" if changed else b"old")
            if not apply:
                self.assertFalse((d/"calls").exists())
            if changed:
                calls = (d/"calls").read_text()
                self.assertIn("-b org.thea.TVKGPU", calls)
                self.assertEqual("-b org.thea.TVKAccel" in calls, action=="install")
                self.assertEqual("-b org.thea.TVKScreen" in calls, screen)
                self.assertEqual(next(d.glob("lib/TVKAccel-backup.*/original.kc")).read_bytes(), b"old")

    def test_the_screen_driver_stays_in_the_collection(self):
        self.exercise(screen=True)
        self.exercise(action="remove", old=True, screen=True)

    def test_a_collection_that_lost_the_screen_driver_is_not_installed(self):
        self.exercise(screen=True, fault="dropped")

    def test_dry_run_does_not_modify_files_or_call_kmutil(self):
        self.exercise(apply=False)

    def test_install_includes_both_drivers_and_removal_keeps_gpu_only(self):
        self.exercise()
        self.exercise("remove", True)

    def test_failed_first_install_removes_new_payloads(self):
        self.exercise(fault="move")
        self.exercise(fault="missing")

    def test_failed_replacement_restores_both_payloads_and_collection(self):
        for fault in ("create","inspect","wrong","duplicate","sync"):
            with self.subTest(fault=fault):
                self.exercise(old=True, fault=fault)

    def test_failed_removal_restores_the_pair_and_collection(self):
        self.exercise("remove", True, "stale")
        self.exercise("remove", True, "sync")
