"""Exercise disposable copies of the installation scripts. Never use real bundles or macOS tools."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

here = Path(__file__).resolve().parent
bash = Path("C:/Program Files/Git/bin/bash.exe") if os.name == "nt" else Path("/bin/bash")
script = (here / "manage.sh").read_text()
# No environment-controlled destination or privilege bypass in the shipped script.
# Rewrite these literals in the disposable copy only. All renames stay in the fixture.
bindings = {
    "/Library/": "$PWD/library/",
    "/usr/libexec/PlistBuddy": "fake_plist",
    "$EUID == 0": "1 == 1",
}
for key, value in bindings.items():
    assert key in script
    script = script.replace(key, value)
prefix = r'''
uname() { echo Darwin; }
sysctl() { echo MacBook7,1; }
sw_vers() { echo 12.7.6; }
kmutil() {
    echo "$*" >> calls
    if [[ $1 == showloaded ]]; then cat loaded; fi
}
fake_plist() {
    case "$2" in
        *Identifier) sed -n 1p "$3" ;;
        *Version) sed -n 2p "$3" ;;
        *Executable) echo TVKGPU ;;
        *) return 2 ;;
    esac
}
codesign() { [[ ! -f $3/badsig ]]; }
ditto() { cp -R "$1" "$2"; }
chown() { :; }
chmod() { :; }
mv() {
    if [[ -f reject && $1 == *stage* ]]; then return 1; fi
    command mv "$@"
}
'''
script = script.replace('dst=$PWD/',prefix+'\ndst=$PWD/')
assert prefix in script

swap = (here / "swap-kext.sh").read_text().replace("/System/Library/", "$PWD/system/")
for key, value in bindings.items():
    swap = swap.replace(key, value)
swap = swap.replace("$EUID != 0", "1 != 1")
assert "/Library/" not in swap and "/usr/libexec/" not in swap and "$EUID" not in swap
swap_stubs = prefix + r"""
nvram() { printf 'csr-active-config\t%s\n' "$(cat csr)"; }
kmutil() {
    echo "$*" >> calls
    case "$1" in
        create)
            while [[ $# -gt 1 && $1 != -A ]]; do shift; done
            [[ $1 == -A ]] || return 1
            echo new > "$2" ;;
        inspect) cat listing ;;
        *) return 1 ;;
    esac
}
sync() {
    if [[ -f interrupt ]]; then command rm interrupt; kill -TERM $$; fi
    [[ ! -f fail_sync ]]
}
"""
swap = swap.replace('export PATH=', swap_stubs+'\nexport PATH=')
assert swap_stubs in swap
# A signal right after the first command of the undo must not stop it.
head, first, rest = re.split(r"(restore\(\) \{\n[^\n]*\n)", swap)
swap = head + first + "    if [[ -f interrupt_undo ]]; then kill -TERM $$; fi\n" + rest

def simulate(action="upgrade", loaded="1.3.53", installed="1.3.53", candidate="1.3.57",
             bundle="org.thea.TVKGPU", fault=None, apply=True, success=False):
    with tempfile.TemporaryDirectory(dir=here) as d:
        base = Path(d)
        (base/"install").mkdir()
        (base/"install/manage.sh").write_bytes(script.encode())
        (base/"install/swap-kext.sh").write_bytes(swap.encode())
        kc = base/"library/KernelCollections/AuxiliaryKernelExtensions.kc"
        if action=="swap":
            kc.parent.mkdir(parents=True)
            kc.write_bytes(b"old")
            (base/"csr").write_text("unexpected" if fault=="sip" else "%03%0a%00%00")
            row = "org.thea.TVKGPU 1.3.57"
            if fault=="undo":
                (base/"interrupt_undo").touch()
            if fault in ("inspect","undo"):
                row += "0"
            if fault=="duplicate":
                row += "\n" + row
            (base/"listing").write_bytes((row+"\n").encode())
            if fault=="interrupt":
                (base/"interrupt").touch()
            if fault=="sync":
                (base/"fail_sync").touch()
        dst = base/"library/Extensions/TVKGPU.kext"
        src = base/"build/TVKGPU.kext"
        dst.parent.mkdir(parents=True)
        for path, version, ident in [(src,candidate,"org.thea.TVKGPU"),(dst,installed,bundle)]:
            if version:
                (path/"Contents/MacOS").mkdir(parents=True)
                (path/"Contents/Info.plist").write_bytes(f"{ident}\n{version}\n".encode())
                (path/"Contents/MacOS/TVKGPU").write_text(version)
        if fault=="rename":
            (base/"reject").touch()
        if fault=="signature":
            (src/"badsig").touch()
        line=f"191 0 0x0 0xd000 0xd000 org.thea.TVKGPU ({loaded}) UUID <16>\n" if loaded else ""
        if fault=="conflict":
            line+="org.thea.TVKProbe (1.2.0)\n"
        (base/"loaded").write_bytes(line.encode())
        command = ["install/swap-kext.sh"] if action=="swap" else ["install/manage.sh",action]
        result=subprocess.run([bash,"--noprofile","--norc",*command,
                               *(["--apply"] if apply else [])],cwd=base,capture_output=True,
                              env=dict(os.environ,TEMP=d,TMP=d))
        assert (result.returncode==0)==success,(action,loaded,fault,result)
        calls=(base/"calls").read_text().splitlines() if (base/"calls").exists() else []
        def version(path):
            return (path/"Contents/MacOS/TVKGPU").read_text() if path.exists() else None
        archives=list((base/"library").glob("TVKGPU-*/TVKGPU.kext"))
        if action=="swap":
            if apply and success:
                assert version(dst)==candidate and kc.read_bytes()==b"new\n"
                archive, = archives
                assert version(archive)==installed
                assert (archive.parent/kc.name).read_bytes()==b"old"
                assert [c.split()[0] for c in calls]==["create","inspect"]
                assert calls[0].split("-b ")[1:]==["org.thea.TVKGPU"]
            else:
                assert version(dst)==installed and kc.read_bytes()==b"old"
                assert not list(kc.parent.glob("*.restore"))
                if fault in ("inspect","duplicate","sync","interrupt","undo"):
                    assert b"are back in place" in result.stderr
                    assert (b"did not confirm" in result.stderr)==(fault=="sync")
                    assert len(calls)==2
                else:
                    assert not calls
            return
        if not apply:
            assert not calls and not archives and version(dst)==installed
        elif success:
            assert version(dst)==(None if action=="remove" else candidate)
            if installed:
                assert len(archives)==1 and version(archives[0])==installed
                assert archives[0].parent.name in result.stdout.decode()
                if action=="upgrade":
                    assert installed in archives[0].parent.name
            else:
                assert not archives
            assert calls[0]=="showloaded"
            if loaded or action=="remove":
                assert calls==["showloaded"]
            else:
                assert len(calls)==2 and calls[1].startswith("load -p ")
        else:
            assert version(dst)==installed and all(c=="showloaded" for c in calls)

simulate(apply=False,success=True)
simulate(success=True)
simulate(loaded=None,success=True)
simulate(action="remove",loaded=None,success=True)
simulate(action="remove")
simulate(action="install",loaded=None,installed=None,success=True)
simulate(action="install",loaded=None,installed=None,candidate="1.3.13")
simulate(action="install",loaded=None,installed=None,candidate="1.3.1")
simulate(action="install",loaded=None)
simulate(installed=None)
simulate(installed="1.3.57")
simulate(loaded="1.3.54",installed="1.3.54",success=True)
simulate(loaded="1.3.55",installed="1.3.55",success=True)
simulate(loaded="1.3.56",installed="1.3.56",success=True)
simulate(candidate="1.3.13")
simulate(loaded="1.3.57")
simulate(loaded="1.0.0",installed="1.0.0")
simulate(loaded="1.0.0")
simulate(bundle="org.example.TVKGPU")
for problem in ["conflict","signature","rename"]:
    simulate(fault=problem)
print("Passed upgrade dry run, backups, loaded deferral, rollback and refusal paths")
simulate("swap",apply=False,success=True)
simulate("swap",success=True)
simulate("swap",installed="1.3.1",success=True)
simulate("swap",installed="1.3.7",success=True)
simulate("swap",candidate="1.3.1")
simulate("swap",installed="1.3.28",success=True)
simulate("swap",installed="1.3.32",success=True)
simulate("swap",installed="1.3.35",success=True)
simulate("swap",installed="1.3.38",success=True)
simulate("swap",installed="1.3.40",success=True)
simulate("swap",installed="1.3.53",success=True)
simulate("swap",installed="1.3.54",success=True)
simulate("swap",installed="1.3.55",success=True)
simulate("swap",installed="1.3.56",success=True)
simulate("swap",installed="1.3.57")
for problem in ["sip","signature","rename","inspect","duplicate","sync","interrupt","undo"]:
    simulate("swap",fault=problem)
print("Passed swap preview, version and SIP checks, collection inspection and rollback")
