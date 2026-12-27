"""Exercise a disposable copy of manage.sh. Never use real bundles or macOS tools."""
from pathlib import Path
import os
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

def simulate(action="upgrade", loaded="1.1.0", installed="1.1.0", candidate="1.2.0",
             bundle="org.thea.TVKGPU", fault=None, apply=True, success=False):
    with tempfile.TemporaryDirectory(dir=here) as d:
        base = Path(d)
        (base/"install").mkdir()
        (base/"install/manage.sh").write_bytes(script.encode())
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
            line+="org.thea.TVKProbe (1.1.0)\n"
        (base/"loaded").write_bytes(line.encode())
        result=subprocess.run([bash,"--noprofile","--norc","install/manage.sh",action,
                               *(["--apply"] if apply else [])],cwd=base,capture_output=True,
                              env=dict(os.environ,TEMP=d,TMP=d))
        assert (result.returncode==0)==success,(action,loaded,fault,result)
        calls=(base/"calls").read_text().splitlines() if (base/"calls").exists() else []
        def version(path):
            return (path/"Contents/MacOS/TVKGPU").read_text() if path.exists() else None
        archives=list((base/"library").glob("TVKGPU-*/TVKGPU.kext"))
        if not apply:
            assert not calls and not archives and version(dst)==installed
        elif success:
            assert version(dst)==candidate
            assert len(archives)==1 and version(archives[0])==installed
            assert installed in archives[0].parent.name
            assert archives[0].parent.name in result.stdout.decode()
            assert calls[0]=="showloaded"
            if loaded:
                assert calls==["showloaded"]
            else:
                assert len(calls)==2 and calls[1].startswith("load -p ")
        else:
            assert version(dst)==installed and all(c=="showloaded" for c in calls)

simulate(apply=False,success=True)
simulate(success=True)
simulate(loaded=None,success=True)
simulate(action="remove")
simulate(action="install",loaded=None)
simulate(installed=None)
simulate(installed="1.2.0")
simulate(candidate="1.1.0")
simulate(loaded="1.2.0")
simulate(loaded="1.0.0",installed="1.0.0")
simulate(loaded="1.0.0")
simulate(bundle="org.example.TVKGPU")
for problem in ["conflict","signature","rename"]:
    simulate(fault=problem)
print("Passed upgrade dry run, backups, loaded deferral, rollback and refusal paths")
