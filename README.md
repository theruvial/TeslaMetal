# TeslaMetal

An experimental graphics driver that runs Vulkan, and a small part of Metal, on the **NVIDIA GeForce 320M** under **macOS Monterey**. Apple never made a Metal driver for this chip.

![A cube drawn by the GeForce 320M through this driver](docs/cube.png)

> **This is experimental and made for one machine.** It has only ever run on a MacBook7,1 (2010) with macOS 12.7.6. It includes a kernel extension that programs the GPU directly, so a bug can freeze or crash the Mac. Don't use it on a computer that holds anything you'd miss.

## What works

- Vulkan in a window and full screen, for our own test programs
- Metal drawing for programs you start with our library: buffers, textures, samplers, depth, stencil, blending, indexed and instanced drawing, and copies. 190 of 190 drawing checks passed on the chip on 2026-12-27.

A spinning cube on the MacBook7,1, without a frame limit:

| Test | Frames per second |
|---|---|
| Vulkan, 640x480 | 122 |
| Metal, 640x480 | 121 |
| Vulkan, 1280x800 full screen | 54 |

These count the frames handed to macOS. The screen may show fewer.

## What doesn't work

- The macOS desktop doesn't use it, and neither do normal apps. Getting there is the goal.
- Metal compute, and most of the larger Metal interface. Color targets are RGBA8 and BGRA8 only.
- Sleep is untested. Keep the Mac awake while the driver is loaded.
- Programs have to run as root.
- Other chips. The memory addresses are the ones measured on this Mac model.

## How it fits together

1. `vulkan/kext/`, `vulkan/core/` and `vulkan/hw/`: **TVKGPU**, the kernel extension. It starts the chip, manages its memory and submits work.
2. `vulkan/driver/` and `vulkan/mesa/`: the Vulkan driver, a macOS port of tesla-vulkan with Mesa's shader compiler.
3. `translator/`: turns compiled Metal shaders into SPIR-V, based on metal2vulkan.
4. `metal/`: the Metal layer on top of Vulkan. `TVKMetalCreateDevice()` returns a device, and `libTVKMetalInsert.dylib` hands it to a program you start with `DYLD_INSERT_LIBRARIES`.

## Building

You need the Xcode command line tools on the Mac, Python 3, and Rust `nightly-2026-11-03` with the `x86_64-apple-darwin` target.

```bash
# 1. The shader translator (it can also be built on another computer)
cd translator
cargo +nightly-2026-11-03 build --release -p tvk-m2v --target x86_64-apple-darwin
cp target/x86_64-apple-darwin/release/libtvk_m2v.a .
cd ..

# 2. The Vulkan driver, the Metal layer and the tests, into build/
bash build-on-mac.sh metal

# 3. The kernel extension and its test tool, into vulkan/build/. This loads nothing.
bash build-on-mac.sh kext
```

## Running

The kernel extension isn't signed with an Apple developer certificate, so macOS only loads it with System Integrity Protection relaxed and your approval in Security & Privacy. That makes the Mac less secure. **Keep another way to start the Mac**, such as a boot entry with `tvkoff=1`, which turns the driver off.

`vulkan/install/manage.sh` upgrades an installed 1.1.0 to 1.2.0. There is no installer for a first install yet.

The driver does nothing to the chip unless boot arguments ask for it:

| Boot argument | Meaning |
|---|---|
| `tvkgpu=1` | Only read the chip's state |
| `tvkgpu=2` | Also start and stop the chip |
| `tvkgpu=3` | Everything, including running programs on it |
| `tvkmb=32` | Use 32 MiB of video memory instead of 16 |
| `tvksys=64` | Allow up to 64 MiB of normal memory for copies |
| `tvkoff=1` | Keep the driver off, whatever else is set |

Run the low-level checks before anything else, and stop at the first failure:

```bash
cd vulkan
sudo bash raw/run.sh 7 out --require-system
cd ..
```

Then the Metal cube:

```bash
sudo env DYLD_INSERT_LIBRARIES="$PWD/build/libTVKMetalInsert.dylib" TVK_PRESENT=quad TVK_SURFACE=reuse \
  ./build/tvk-metal-cube --fps 0 --seconds 30
```

## How it was made

Thea Arcadia runs the project. Most of the code was written with AI assistants (Claude, Codex and Muse) and tested on the real MacBook. The chip knowledge comes from open source drivers, mainly nouveau. No code from Apple's or NVIDIA's own macOS drivers is included.

## Licence

TeslaMetal's own code is MIT. The shader translator is GPL-2.0-or-later or LGPL-3.0-or-later, your choice. [CREDITS.md](CREDITS.md) lists every part.
