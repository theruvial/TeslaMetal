# SPDX-License-Identifier: MIT
"""Exercise disposable copies of the video firmware scripts. No real firmware, no macOS tools."""
from pathlib import Path
import os
import plistlib
import subprocess
import tempfile

here = Path(__file__).resolve().parent
bash = Path("C:/Program Files/Git/bin/bash.exe") if os.name == "nt" else Path("/bin/bash")
SIZES = {"nvaf_fuc084": 66048, "nvaf_fuc085": 50688, "nvaf_fuc086": 16128, "vuc-h264-0": 6400}

# The shipped plist must parse and point at the wrapper.
with open(here / "local.tvk.video.plist", "rb") as f:
    plist = plistlib.load(f)
assert plist["Label"] == "local.tvk.video"
assert plist["ProgramArguments"] == ["/bin/bash", "/Library/TVK/tvk-video-load.sh"]
assert plist["RunAtLoad"] is True

for name in ("video-load-install.sh", "video-load-remove.sh", "tvk-video-load.sh"):
    subprocess.run([bash, "-n", here / name], check=True)

STUBS = r"""
uname() { echo Darwin; }
sysctl() {
    case "$*" in
        *hw.model*) echo MacBook7,1 ;;
        *kern.bootargs*) cat bootargs 2>/dev/null || echo 'tvkvideo=1' ;;
        *) return 1 ;;
    esac
}
sw_vers() { echo 12.7.6; }
launchctl() {
    echo "launchctl $*" >> calls
    case "$1" in
        bootstrap) if [[ -f fail_bootstrap ]]; then rm fail_bootstrap; false; fi ;;
        print) echo 'state = running' ;;
        bootout) true ;;
        *) true ;;
    esac
}
chown() { echo "chown $*" >> calls; }
chmod() { echo "chmod $*" >> calls; command chmod "$@" 2>/dev/null || true; }
install() {
    echo "install $*" >> calls
    local mode= dir=0
    local operands=()
    while [[ $# -gt 0 ]]; do
        case "$1" in
            -d) dir=1; shift ;;
            -o|-g) shift 2 ;;
            -m) mode=$2; shift 2 ;;
            *) operands+=("$1"); shift ;;
        esac
    done
    if [[ $dir == 1 ]]; then
        mkdir -p "${operands[@]}"
    else
        cp "${operands[0]}" "${operands[1]}"
        command chmod "$mode" "${operands[1]}" 2>/dev/null || true
    fi
}
stat() {
    if [[ $2 == %Lp ]]; then
        awk -v p="$3" '$1=="install" && $NF==p {for (i=1;i<=NF;i++) if ($i=="-m") m=$(i+1)} END {print m}' calls
    else
        echo root:wheel
    fi
}
sudo() {
    if [[ $1 == -u ]]; then shift 2; fi
    "$@"
}
clang() {
    echo "clang $*" >> calls
    local out=
    while [[ $# -gt 0 ]]; do
        if [[ $1 == -o ]]; then out=$2; fi
        shift
    done
    printf 'fake loader\n' >"$out"
    command chmod +x "$out"
}
sync() { true; }
sleep() { true; }
file() { echo "$1: Mach-O 64-bit executable x86_64"; }
xattr() { return 1; }
"""


def transformed(name):
    script = (here / name).read_text()
    # No environment-controlled destination in the shipped scripts. Rewrite
    # literals in the disposable copy only; everything stays in the fixture.
    for key, value in {
        "/Library/": "$PWD/library/",
        "/var/log/": "$PWD/varlog/",
        "/tmp/tvk-video-build.": "$PWD/tmp/tvk-video-build.",
        "[[ -x /usr/bin/clang ]]": "[[ -n $(command -v clang) ]]",
        "/usr/bin/clang": "clang",
        "$EUID": "0",
        # Git Bash on NTFS cannot mark extensionless fixture files executable.
        "[[ -x $loader_src ]]": "[[ -f $loader_src ]]",
        "[[ -x $loader_src &&": "[[ -f $loader_src &&",
        "[[ ! -x $loader ||": "[[ ! -f $loader ||",
    }.items():
        script = script.replace(key, value)
    assert "/Library/" not in script and "$EUID" not in script
    marker = "export PATH=/usr/bin:/bin:/usr/sbin:/sbin\n"
    assert marker in script
    return script.replace(marker, marker + STUBS)


def make_fixture(base):
    install_dir = base / "vulkan/install"
    install_dir.mkdir(parents=True)
    for name in ("video-load-install.sh", "video-load-remove.sh", "tvk-video-load.sh"):
        (install_dir / name).write_bytes(transformed(name).encode())
    (install_dir / "local.tvk.video.plist").write_bytes(
        (here / "local.tvk.video.plist").read_bytes())
    (base / "vulkan/video").mkdir(parents=True)
    (base / "vulkan/backend").mkdir(parents=True)
    for rel in ("video/tvkvideo.c", "video/decode.c", "video/h264.c",
                "video/vp4.c", "backend/tvk_iokit.c"):
        (base / "vulkan" / rel).write_text("/* fixture */\n")
    fw = base / "fw"
    fw.mkdir()
    for name, size in SIZES.items():
        (fw / name).write_bytes(bytes(size))  # made-up bytes, exact sizes only
    (base / "library/LaunchDaemons").mkdir(parents=True)
    (base / "varlog").mkdir()
    (base / "tmp").mkdir()
    return base


def run(base, *args):
    return subprocess.run(
        [bash, "--noprofile", "--norc", *args], cwd=base, capture_output=True,
        text=True, timeout=60,
        env=dict(os.environ, TEMP=str(base), TMP=str(base),
                 SUDO_USER="tester", SUDO_UID="501"))


def make_executable(path):
    path.chmod(0o755)
    subprocess.run([bash, "-c", f"chmod +x '{path.as_posix()}'"], check=True)


def calls(base):
    path = base / "calls"
    return path.read_text().splitlines() if path.exists() else []


def installed_modes(base):
    modes = {}
    for line in calls(base):
        parts = line.split()
        if parts and parts[0] == "install" and "-m" in parts and "-d" not in parts:
            modes[Path(parts[-1]).name] = parts[parts.index("-m") + 1]
    return modes


with tempfile.TemporaryDirectory(dir=here) as d:
    base = make_fixture(Path(d))
    script = "vulkan/install/video-load-install.sh"

    # Dry run verifies sizes and changes nothing.
    r = run(base, script, "fw")
    assert r.returncode == 0 and "Dry run only" in r.stdout, r
    assert not (base / "library/TVK").exists() and not calls(base)

    # Wrong size is refused even in dry run.
    (base / "fw/vuc-h264-0").write_bytes(bytes(6399))
    r = run(base, script, "fw")
    assert r.returncode != 0 and "exactly 6400" in r.stderr, r
    (base / "fw/vuc-h264-0").write_bytes(bytes(6400))

    # Prebuilt loader dry run is accepted and named in the plan.
    prebuilt = base / "my-loader"
    prebuilt.write_text("fake loader\n")
    make_executable(prebuilt)
    r = run(base, script, "fw", "--loader", "my-loader")
    assert r.returncode == 0 and "prebuilt my-loader" in r.stdout, r
    assert not (base / "library/TVK").exists()

    # Apply: build loader as sudo user, install with approved modes, bootstrap.
    r = run(base, script, "fw", "--apply")
    assert r.returncode == 0, r
    video = base / "library/TVK/video"
    for name, size in SIZES.items():
        assert (video / name).stat().st_size == size
    assert installed_modes(base) == {
        "nvaf_fuc084": "600", "nvaf_fuc085": "600", "nvaf_fuc086": "600",
        "vuc-h264-0": "644", "tvk-metal-video": "755",
        "tvk-video-load.sh": "755", "local.tvk.video.plist": "644",
    }, installed_modes(base)
    assert any(c.startswith("clang ") for c in calls(base))
    assert any("bootstrap system" in c for c in calls(base))
    assert list((base / "library").glob("TVK-video-backup.*"))
    assert "video load" in r.stdout or "Daemon" in r.stdout

    remove = "vulkan/install/video-load-remove.sh"
    plist = base / "library/LaunchDaemons/local.tvk.video.plist"

    # Off dry run changes nothing; off apply removes only the plist.
    r = run(base, remove, "off")
    assert r.returncode == 0 and plist.exists(), r
    r = run(base, remove, "off", "--apply")
    assert r.returncode == 0 and not plist.exists() and video.exists(), r

    # Unknown file in the firmware directory blocks removal.
    (video / "mystery").write_text("x")
    r = run(base, remove, "remove", "--apply")
    assert r.returncode != 0 and video.exists(), r
    (video / "mystery").unlink()

    # Remove apply deletes the lot, keeps a copy, and is idempotent.
    r = run(base, remove, "remove", "--apply")
    assert r.returncode == 0, r
    assert not video.exists()
    assert not (base / "library/TVK/tvk-metal-video").exists()
    assert list((base / "library").glob("TVK-video-removed.*"))
    r = run(base, remove, "remove", "--apply")
    assert r.returncode == 0 and "already removed" in r.stdout, r

# Rollback: bootstrap failure restores the previous plist and removes new files.
with tempfile.TemporaryDirectory(dir=here) as d:
    base = make_fixture(Path(d))
    plist = base / "library/LaunchDaemons/local.tvk.video.plist"
    plist.write_text("old plist\n")
    (base / "fail_bootstrap").touch()
    r = run(base, "vulkan/install/video-load-install.sh", "fw", "--apply")
    assert r.returncode != 0, r
    assert plist.read_text() == "old plist\n"
    assert not (base / "library/TVK/video/nvaf_fuc084").exists()
    assert "back in place" in r.stderr, r


def wrapper_case(mode, bootargs="tvkvideo=1", retry="30"):
    with tempfile.TemporaryDirectory(dir=here) as d:
        base = make_fixture(Path(d))
        video = base / "library/TVK/video"
        video.mkdir(parents=True)
        for name, size in SIZES.items():
            (video / name).write_bytes(bytes(size))
        (base / "bootargs").write_text(bootargs + "\n")
        counter = (base / "loader-calls").as_posix()
        loader = base / "library/TVK/tvk-metal-video"
        loader.write_text(f"""#!/bin/bash
n=0
[[ -f {counter} ]] && n=$(cat {counter})
n=$((n + 1))
echo "$n" >{counter}
case {mode} in
    transient2) if [[ $n -lt 3 ]]; then echo 'Cannot open TVKGPU.' >&2; exit 1; fi
                echo 'video load: ok' ;;
    already) echo 'video load: already on' ;;
    latch) echo 'video load: off until restart' >&2; exit 1 ;;
    generic) echo 'video load: failed' >&2; exit 1 ;;
    always) echo 'Cannot open TVKGPU.' >&2; exit 1 ;;
esac
""")
        make_executable(loader)
        script = (base / "vulkan/install/tvk-video-load.sh").read_text()
        script = script.replace("retry_seconds=180", f"retry_seconds={retry}")
        (base / "vulkan/install/tvk-video-load.sh").write_bytes(script.encode())
        r = run(base, "vulkan/install/tvk-video-load.sh")
        count = int((base / "loader-calls").read_text()) if (base / "loader-calls").exists() else 0
        return r, count


r, n = wrapper_case("transient2")
assert r.returncode == 0 and n == 3 and "video load: ok" in r.stdout, (r, n)
r, n = wrapper_case("already")
assert r.returncode == 0 and n == 1, (r, n)
r, n = wrapper_case("latch")
assert r.returncode == 0 and n == 1 and "not retrying" in r.stdout, (r, n)
r, n = wrapper_case("generic")
assert r.returncode == 0 and n == 1 and "not retrying" in r.stdout, (r, n)
r, n = wrapper_case("already", bootargs="tvkshare=1")
assert r.returncode == 0 and n == 0 and "tvkvideo=1" in r.stdout, (r, n)
r, n = wrapper_case("always", retry="0")
assert r.returncode == 1 and n == 1 and "giving up" in r.stdout, (r, n)

print("Passed video firmware dry run, refusal, install modes, rollback, off/remove")
print("Passed wrapper retry, already-on, latch, boot-argument and deadline paths")
