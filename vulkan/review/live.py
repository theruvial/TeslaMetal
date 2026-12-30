"""Exercise the backend against a separately compiled TVK1 kernel.

Use the current kernel with optional features off. TVK_LEGACY_ROOTS may
also name pre-1.2 Vulkan source trees, separated by the OS path separator.
"""
import os
import re
from pathlib import Path
import subprocess
import tempfile
import sys
from unittest.mock import patch

here = Path(__file__).resolve().parent
candidate = here.parent
tools = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))


def check_shader(name, words):
    """Check SPIR-V 1.0 interfaces independently of the assemblers.

    StorageClass Uniform is 2 even though Decoration Uniform is 26.
    A regeneration comparison alone missed that name collision.
    """
    assert words[:2] == [0x07230203, 0x10000]
    inst = []
    i = 5
    while i < len(words):
        n, op = divmod(words[i], 65536)
        assert n and i+n <= len(words)
        inst.append((op, words[i+1:i+n]))
        i += n
    pointers = {a[0]: a[1] for op, a in inst if op == 32}
    variables = {a[1]: a[2] for op, a in inst if op == 59}
    for op, a in inst:
        if op == 59:
            assert pointers[a[0]] == a[2] and a[2] in (0, 1, 2, 3), (name, a)
    entry, = [a for op, a in inst if op == 15]
    assert set(entry[4:]) == {v for v, storage in variables.items() if storage in (1, 3)}
    assert entry[0] == (0 if name in ("vertex", "attribute_vs", "uniform_vs") else 4)
    descriptors = [v for v, storage in variables.items() if storage in (0, 2)]
    if name in ("vertex", "uniform_vs", "texture_fs"):
        binding, = descriptors
        assert variables[binding] == (0 if name == "texture_fs" else 2)
        assert (71, [binding, 33, 0]) in inst and (71, [binding, 34, 0]) in inst
    else:
        assert not descriptors
    if name == "vertex":
        assert any(op == 145 for op, _ in inst)  # OpMatrixTimesVector
        assert any(op == 72 and a[1:] == [0, 7, 16] for op, a in inst)  # MatrixStride


modules = set()
for header in ("live/shaders.h", "features/words.h"):
    source = (candidate / header).read_text()
    for name, body in re.findall(r"uint32_t (\w+)\[\] = \{([^}]*)\}", source):
        check_shader(name, [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", body)])
        modules.add(name)
assert modules == {"vertex", "fragment", "attribute_vs", "uniform_vs", "color_fs", "texture_fs"}
print("Six application SPIR-V interfaces checked.")

legacy_roots = [Path(p).resolve() for p in os.getenv("TVK_LEGACY_ROOTS", "").split(os.pathsep) if p]
if not legacy_roots:
    print("Historical kernel comparison skipped (TVK_LEGACY_ROOTS unset).")
for old in [candidate, *legacy_roots]:
    if old != candidate:
        # Strip exactly the additive declarations before comparing the old ABI.
        abi = (candidate / "core/tvk_abi.h").read_text()
        assert "TVK_BUF_GPU_READONLY = 1," in abi
        legacy = re.sub(r"// Optional 1.2 extension.*?define TVK_IMPORT_MAX_TOTAL[^\n]*", "enum { TVK_BUF_GPU_READONLY = 1 };                  // buffer create flags", abi, flags=re.S)
        legacy = re.sub(r"\n\n// Both page aligned\..*?TVK_AT\(tvk_import_req, size, 24\);", "", legacy, flags=re.S)
        # Recovery statuses. New values at the end, old clients never see them with tvkrecover off.
        legacy = re.sub(r"\n    TVK_E_(REBIND|BATCH),[^\n]*", "", legacy)
        # Published headers can have different comments.
        def declarations(text):
            return re.sub(r"//[^\n]*", "", text)
        assert declarations((old / "core/tvk_abi.h").read_text()) == declarations(legacy)
    with tempfile.TemporaryDirectory(dir=here) as tmp:
        def run(tool, *args):
            subprocess.run([tool, *args], cwd=tmp, check=True, timeout=60,
                           env=dict(os.environ, TMP=tmp, TEMP=tmp))

        clang = tools / "clang.exe"
        objects = []
        for src in (old / "core/tvk_core.c", old / "hw/device.c", here / "legacy.cpp"):
            obj = src.stem + ".obj"
            objects.append(obj)
            run(clang, "-O2", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror",
                "-fno-exceptions", "-fno-rtti", "-I", old / "core", "-I", old / "include",
                "-I", old / "kext", "-c", src, "-o", obj)
        run(tools / "lld-link.exe", "/dll", "/noentry", "/nodefaultlib", "/out:legacy.dll", *objects)
        backend = candidate / "backend"
        run(clang, "-O2", "-std=c11", "-Wall", "-Werror", "-fuse-ld=lld",
            *(["-DTVK_CURRENT_KERNEL"] if old == candidate else []),
            "-DTVK_FAKE_IOKIT", "-DTVK_SHADOW_SELECTORS", "-I", candidate / "core", "-I", backend,
            backend / "tvk_iokit.c", backend / "tvk_platform_iokit.c", here / "legacy_client.c",
            "legacy.lib", "-o", "trial.exe")
        run(Path(tmp) / "trial.exe")
        print("Current backend passed", old.name, "TVK1 externalMethod round trip (simulated IOKit and GPU).")


# Inspect the Mach-O objects themselves. A source declaration does not imply
# that the relevant platform #ifdef enabled the generated dispatch entry.
audit = candidate / "build-tools/audit"


def symbols(*args):
    return subprocess.run([tools / "llvm-nm.exe", *args], cwd=audit, check=True,
                          capture_output=True, text=True, timeout=60).stdout


wsi = set("""
CreateMacOSSurfaceMVK CreateMetalSurfaceEXT DestroySurfaceKHR
GetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceCapabilitiesKHR
GetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfacePresentModesKHR
CreateSwapchainKHR DestroySwapchainKHR GetSwapchainImagesKHR
AcquireNextImageKHR AcquireNextImage2KHR QueuePresentKHR
GetDeviceGroupPresentCapabilitiesKHR GetDeviceGroupSurfacePresentModesKHR
GetPhysicalDevicePresentRectanglesKHR
""".split())
slots = set(re.findall(r"_tvk_(\w+)", symbols("--undefined-only", "generated_tesla_tvk_entrypoints.c.o")))
assert wsi <= slots, ("absent dispatch slots", wsi - slots)
compiled = symbols("--defined-only", "--extern-only", *(p.name for p in audit.glob("*.o")))
implemented = set(re.findall(r"_tvk_(\w+)", compiled))
assert wsi <= implemented, ("absent WSI definitions", wsi - implemented)
assert "_vk_icdGetInstanceProcAddr" in compiled
required = {"CreateInstance"}
for src in ("vulkan-tests/setup.h", "live/main.m", "features/run.c"):
    required.update(re.findall(r"\bX\(([A-Z]\w*)\)", (candidate / src).read_text()))
resolved = implemented | set(re.findall(r"_vk_common_(\w+)", compiled))
assert required <= resolved, ("missing program dependencies", required - resolved)
print(len(wsi), "WSI slots and", len(required), "program entry point definitions in Mach-O objects.")

# Exercise the Mac planner on actual cross objects and stop before the SDK link.
sys.path.insert(0, str(candidate / "build-tools"))
import link


class LinkPlanned(Exception):
    pass


with tempfile.TemporaryDirectory(dir=here) as tmp:
    output = Path(tmp)
    objects = [p.name for p in audit.glob("*.o")]
    table = symbols("-m", *objects)

    def plan(cmd, **kwargs):
        if cmd[0] == "nm":
            assert cmd[1:] == ["-m", *objects]
            kwargs["stdout"].write(table)
            return
        assert cmd[0] == "clang++" and cmd[-2:] == ["-o", output / "libvulkan_tesla.dylib"]
        assert {"IOKit", "AppKit", "QuartzCore", "CoreVideo", "IOSurface"} <= set(cmd)
        assert not any("-Wl,-U,_tvk_" + name in cmd for name in wsi)
        assert "-Wl,-U,_tvk_CreateSharedSwapchainsKHR" in cmd
        raise LinkPlanned

    with patch.object(link.sp, "run", plan):
        try:
            link.link(objects, output)
        except LinkPlanned:
            pass
        else:
            raise AssertionError("Expected to intercept the SDK link")
    strong = (output / "mesa-required.txt").read_text().splitlines()
    assert not any(s.startswith(("_tvk_", "_vk_", "_wsi_", "_MTL")) for s in strong), strong
    assert "_tvk_CreateSharedSwapchainsKHR" in (output / "mesa-weak.txt").read_text().splitlines()
print("Link command checked with llvm-nm output. SDK link and dyld probe remain untested.")
