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
- Metal compute works for our test kernels: threadgroups, indirect dispatch and writing 2D pictures.
- The test tool can read the chip's clocks. The memory import check passed 10 times out of 10 on 1.3.3.

## Which version this is

This is kext **1.3.21** with its Vulkan driver, Metal layer, translator, accelerator add-on and screen driver, both in `accel-driver/` (2026-12-30).

What the private build of this code did on the test Mac:

- **The GPU now draws the whole desktop.** WindowServer puts the picture together with our Metal layer, the chip copies it into one of four pictures in graphics memory, and the screen switches to it between two refreshes.
- A plain window that moves all the time ran at about 53 to 56 pictures a second. A see-through one with blur ran at about 34. Before, with the processor doing the last part, it was about 22 and 20.
- No tearing was seen by eye with four pictures. With three it tore.
- 60 windows of 1000x700 stayed open with `tvkmove=1`. Without it WindowServer crashed at about 43.
- Our own small screen driver, TVKScreen, stands in for macOS's boot framebuffer.

Not proven on the chip:

- Going back to the processor's path after a fault, and recovery from a stalled shader (`tvkrecover=1`). The chip was not made to fail. `tvkrecover` also doesn't save the page table of the `tvkmove` range.
- Video. In an earlier version a YouTube video froze to one picture every 12 to 26 seconds. It hasn't been tried again.
- Several programs using the driver at once, a second screen, mode changes and system sleep.
- Compute. Its tests passed on the test Mac at earlier private builds, not at this one.

**This published copy itself hasn't been built or run on the Mac.** It passed the checks that run on a PC.

We measured the spinning cube on the same MacBook7,1 with the older 1.3.3 on 2026-12-28, without a frame limit.

| Test | Frames per second |
|---|---|
| Vulkan, 1280x800 full screen, direct | 77 to 89 |
| Vulkan, 1280x800 full screen, copied with the GPU | 66 to 68 |
| Vulkan, 640x480, direct | 151 |
| Metal, 640x480, shortly after startup | About 120 to 135 |

The four-minute direct run at 1280x800 handed 21,347 frames to macOS with no errors. That's about 89 fps. The screen may show fewer.

## Limits and untested work

- You don't get a desktop from this repo alone. The add-on in [accel-driver/](accel-driver/README.md) draws one on the test Mac, but it needs system protections turned off and a sandbox change that isn't here. Normal apps don't use the driver otherwise.
- Metal falls back to copying with `TVK_PRESENT=direct`. Much of the larger Metal interface is still missing.
- A larger set of 190 Metal drawing checks last passed on 1.2.0. The Metal speed below was measured with the older Metal layer.
- Sleep doesn't work and other machines are untested. Keep the Mac awake. The memory addresses come from this one machine.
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

Read the [installation notes](vulkan/install/README.md) first. `manage.sh` can stage 1.3.21 for a first install or upgrade 1.3.13. Check the loaded version after a restart.

The driver leaves the chip alone unless you set a level. By default only root can open it. The demos check for root too.

| Boot argument | Meaning |
|---|---|
| `tvkgpu=1` | Only read the chip's state |
| `tvkgpu=2` | Also start and stop the chip |
| `tvkgpu=3` | Also run programs on the chip |
| `tvkmb=32` | Use 32 MiB of video memory instead of 16. Also takes 64, 96, 128 or 184 (MiB), see [vulkan/ARENA.md](vulkan/ARENA.md) |
| `tvksys=64` | Allow up to 64 MiB of system memory at level 3 if the memory check passes |
| `tvkimport=1` | Let root give the GPU access to pages of the calling program. Needs level 3 and working `tvksys`. `tvkimport=2` also lets WindowServer import its own memory, with `tvkdesktop=1` |
| `tvkdirect=1` | Let root map eligible buffers in the upper 16 MiB directly with `TVK_DIRECT=1`. Needs level 3 and `tvkmb` of 32 or more |
| `tvkconsole=1` | Let local console users open ordinary clients and submit unchecked commands at level 3. Disables import and direct video memory mapping for everyone |
| `tvkdesktop=1` | Let WindowServer (UID 88) open ordinary clients only. It can't import memory unless `tvkimport=2`. This doesn't lift its sandbox |
| `tvkspill=1` | Experimental. Put a tiled picture in normal memory when graphics memory is full. Needs a working `tvksys`. Not tried on the chip |
| `tvkpressure=1` | Log how full graphics memory is when a request for it fails |
| `tvkrecover=1` | Experimental. Restart the graphics engine after a stalled shader, and keep the driver running through display sleep. Never tried with a real stall |
| `tvkscatter=0` or `2` | Never, or always, place tiled pictures in scattered pages. For testing |
| `tvkflip=1` | Let the chip copy finished pictures for the screen and let the add-on switch between them. Needs level 3 and `tvkdesktop=1`. It writes graphics memory from 16 to 41 MiB |
| `tvklate=1` | With `tvkflip=1`: leave a finished picture in graphics memory and write it to normal memory only when something else needs it |
| `tvkmove=1` | When graphics memory is full, copy pictures nobody is using to normal memory, at the same address for shaders. Pictures the size of the screen stay |
| `tvkmoveout=384` | How many MiB of normal memory `tvkmove` may use, up to 448 |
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

## Experimental switches

These are environment variables for programs that use the libraries. All are off unless set to `1`. They passed checks on a PC and gave no proven gain on the test Mac: `TVK_STATE_REUSE`, `TVK_PASS_TABLES`, `TVK_TILE32`, `TVK_LIGHT_SUBMIT`, `TVK_NORMALIZED_FS`, `TVK_LITERAL_FS`, `TVK_CONST_INDEX`, `TVK_NO_DRAW_TIMESTAMPS` (only matters in watch builds).

The Metal layer is built with a retry that frees idle memory and tries again when a request fails. `TVK_PRESSURE=0 bash build-on-mac.sh metal` leaves it out.

A `TVK_WATCH=1` build is for debugging only. Besides logging, it opens `patch-N.dylib` files that root places in `/Library/GPUBundles/tvk/`, into the running program. Don't use such a build otherwise.

## How it was made

Thea Arcadia runs the project. Most of the code was written with AI assistants (Claude, Codex and Muse) and tested on the real MacBook. The chip knowledge comes from open source drivers, mainly nouveau. `accel-driver/` is adapted from NullMoth's GPL driver. No code from Apple's or NVIDIA's own macOS drivers is included.

## Licence

TeslaMetal's own code is MIT, except `accel-driver/`, which is GPL-3.0-only. The shader translator is GPL-2.0-or-later or LGPL-3.0-or-later, your choice. [CREDITS.md](CREDITS.md) lists every part.
