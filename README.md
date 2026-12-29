# TeslaMetal

An experimental graphics driver that runs Vulkan, and a small part of Metal, on the **NVIDIA GeForce 320M** under **macOS Monterey**. Apple never made a Metal driver for this chip.

![A cube drawn by the GeForce 320M through this driver](docs/cube.png)

> **This is experimental and made for one machine.** It has only ever run on a MacBook7,1 (2010) with macOS 12.7.6. It includes a kernel extension that programs the GPU directly, so a bug can freeze or crash the Mac. Don't use it on a computer that holds anything you'd miss.

The kernel extension checks requests and memory pages. It does **not** check the GPU commands inside a program's work. Any program allowed to use the driver could reach memory it shouldn't. Only run programs you trust.

## What works

- Vulkan in a window and full screen for our test programs. The GPU can draw straight into a window surface. The window resized without errors.
- Metal drawing for programs you start with our library. It supports buffers, textures, samplers, depth, stencil, blending, indexed and instanced drawing, and copies. It can fill a buffer and wait before showing the next frame. The wait is capped at one second.
- The Metal layer now also has heaps, events and fences, mip levels, cube and array textures, more than one color target, pipeline caches and function constants. The translator turns large shaders into much smaller programs than before.
- The driver knows both screen layouts seen at startup. With the lid closed, 1.3.1 failed to start the chip. 1.3.3 and later start it.
- The test tool can read the chip's clocks. The memory import check passed 10 times out of 10 on 1.3.3.

## Which version this is

This is kext **1.3.9** with its Vulkan driver, and the newer Metal layer and translator (2026-12-29).

- **1.3.4** passed the chip, memory, import, Metal and live window tests on the test Mac. Two test windows were resized and closed by hand with no crash and no chip errors.
- On **1.3.5**, the Metal layer passed 21 of 21 checks on the test Mac. The raw, import and live window tests haven't been run again since 1.3.4.
- **1.3.6** lets the kext start next to one more object from the add-on in `accel-driver/`. It loads and runs on the test Mac, but the 21 Metal checks haven't been run on it.
- Newer changes: `commit` now waits until shared pictures are stored, drawing shaders read small constants directly, and freed shader code space is used again. In the private tree, with the add-on, 23 of 23 layer tests passed on the test Mac. Freeing shader space under pressure hasn't run on it.
- **1.3.7** to **1.3.9** place pictures in scattered pages when no unbroken run is free, let WindowServer import its own memory (`tvkimport=2`) and allow up to 96 MiB of graphics memory ([how, and the risk](vulkan/ARENA.md)). In the private tree, on the test Mac, 1.3.7 passed 24 of 24 layer tests. 1.3.9 with 96 MiB passed screenshot and memory tests, but **the 24 layer tests haven't been run with 96 MiB**.
- This published copy itself hasn't been built or run on the Mac. It passed the checks that run on a PC.
- The Vulkan cube now keeps drawing while you drag its window's corner. That fix has only passed checks on a PC. **It hasn't run on the Mac.**

We measured the spinning cube on the same MacBook7,1 with the older 1.3.3 on 2026-12-28, without a frame limit.

| Test | Frames per second |
|---|---|
| Vulkan, 1280x800 full screen, direct | 77 to 89 |
| Vulkan, 1280x800 full screen, copied with the GPU | 66 to 68 |
| Vulkan, 640x480, direct | 151 |
| Metal, 640x480, shortly after startup | About 120 to 135 |

The four-minute direct run at 1280x800 handed 21,347 frames to macOS with no errors. That's about 89 fps. The screen may show fewer.

## Limits and untested work

- You don't get a desktop from this repo yet. In experiments with the add-on in [accel-driver/](accel-driver/README.md), the chip drew macOS's login screen, at about 112 ms of chip time per frame. That was checked in screenshots, not by looking at the display. **A logged-in desktop hasn't been run.** Normal apps don't use the driver automatically.
- Metal falls back to copying with `TVK_PRESENT=direct`. Metal compute and much of the larger Metal interface are missing.
- A larger set of 190 Metal drawing checks last passed on 1.2.0. The Metal speed below was measured with the older Metal layer.
- Sleep and other machines are untested. Keep the Mac awake. The memory addresses come from this one machine.
- Treat the new memory and display code as experimental. AI reviews of 1.3.3 and of the fixes after it (not run on the Mac) found problems with direct presentation, memory release and the swap script. Most of those were changed in 1.3.4. The last round of changes hasn't been reviewed again, and the kext's part of it has no test of its own.
- Still open: a failed close or unmap isn't retried.

## How it fits together

1. `vulkan/kext/`, `vulkan/core/` and `vulkan/hw/`: **TVKGPU**, the kernel extension. It starts the chip, manages its memory and submits work.
2. `vulkan/driver/` and `vulkan/mesa/`: the Vulkan driver, a macOS port of tesla-vulkan with Mesa's shader compiler.
3. `translator/`: turns compiled Metal shaders into SPIR-V, based on metal2vulkan.
4. `metal/`: the Metal layer on top of Vulkan. `TVKMetalCreateDevice()` returns a device, and `libTVKMetalInsert.dylib` hands it to a program you start with `DYLD_INSERT_LIBRARIES`.
5. `accel-driver/`: the experimental add-on that shows the GPU to WindowServer. It has its own [README](accel-driver/README.md) and licence.

[translator/BRIDGE.md](translator/BRIDGE.md) explains how the Metal layer, translator and driver talk to each other. Build with `TVK_WATCH=1` to log where frame time goes.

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

# 4. Optional Vulkan demos. The script prints the new run directory.
bash build-on-mac.sh live
```

## Running

The kernel extension has no Apple developer signature. Loading it requires weaker System Integrity Protection settings. macOS may also ask for approval in Security & Privacy. **Keep a recovery boot entry with `tvkoff=1`.**

Read the [installation notes](vulkan/install/README.md) first. `manage.sh` can stage 1.3.9 for a first install or upgrade 1.3.6. Check the loaded version after a restart.

The driver leaves the chip alone unless you set a level. By default only root can open it. The demos check for root too.

| Boot argument | Meaning |
|---|---|
| `tvkgpu=1` | Only read the chip's state |
| `tvkgpu=2` | Also start and stop the chip |
| `tvkgpu=3` | Also run programs on the chip |
| `tvkmb=32` | Use 32 MiB of video memory instead of 16. Also takes 64 or 96, see [vulkan/ARENA.md](vulkan/ARENA.md) |
| `tvksys=64` | Allow up to 64 MiB of system memory at level 3 if the memory check passes |
| `tvkimport=1` | Let root give the GPU access to pages of the calling program. Needs level 3 and working `tvksys`. `tvkimport=2` also lets WindowServer import its own memory, with `tvkdesktop=1` |
| `tvkdirect=1` | Let root map eligible buffers in the upper 16 MiB directly with `TVK_DIRECT=1`. Needs level 3 and `tvkmb` of 32 or more |
| `tvkconsole=1` | Let local console users open ordinary clients and submit unchecked commands at level 3. Disables import and direct video memory mapping for everyone |
| `tvkdesktop=1` | Let WindowServer (UID 88) open ordinary clients only. It can't import memory unless `tvkimport=2`. This doesn't lift its sandbox |
| `tvkoff=1` | Keep the driver off, whatever else is set |

For the full tests use `tvkgpu=3 tvkmb=32 tvksys=64 tvkimport=1`. Leave the other switches off. Run these checks from the repo root. Stop at the first failure. Use a new output directory each time.

```bash
sudo bash vulkan/raw/run.sh 7 out --require-system
sudo vulkan/build/tvk-raw --import
sudo vulkan/build/tvk-raw --clocks
```

The clock report gives several possible rates when the reference clock is unknown. The driver rejects imported pages outside the allowed RAM ranges. It logs up to 32 page refusals per boot.

For the Vulkan cube, change to the run directory printed by the live build. `TVK_PRESENT=direct` uses memory import. It works without `tvkdirect`. The cube checks the pixels first and can fall back to copying. Use `TVK_PRESENT=quad` to try the GPU copy path.

```bash
sudo env TVK_PRESENT=direct ./build/tvk-live --size 640x480 --fps 0 --seconds 30
```

For the Metal cube, run from the repo root.

```bash
sudo env DYLD_INSERT_LIBRARIES="$PWD/build/libTVKMetalInsert.dylib" TVK_PRESENT=quad TVK_SURFACE=reuse \
  ./build/tvk-metal-cube --fps 0 --seconds 30
```

## How it was made

Thea Arcadia runs the project. Most of the code was written with AI assistants (Claude, Codex and Muse) and tested on the real MacBook. The chip knowledge comes from open source drivers, mainly nouveau. `accel-driver/` is adapted from NullMoth's GPL driver. No code from Apple's or NVIDIA's own macOS drivers is included.

## Licence

TeslaMetal's own code is MIT, except `accel-driver/`, which is GPL-3.0-only. The shader translator is GPL-2.0-or-later or LGPL-3.0-or-later, your choice. [CREDITS.md](CREDITS.md) lists every part.
