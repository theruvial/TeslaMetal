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

This is kext **1.3.63** with its Vulkan driver, Metal layer, translator, accelerator add-on and screen driver, both in `accel-driver/` (2027-01-02).

**1.3.63 has run on the test Mac for a short time** (2027-01-02, with `tvkside=1`): the desktop, hardware decoding, display off and on twice, a 720p60 player, and short sleeps on the charger. **After a sleep the screen could stay dark** behind a running desktop: macOS sends the brightness once, about 50 ms before the chip has power, and the driver dropped it. A key press then seemed to do nothing. Switching the display off and on brought the light back. That is fixed in this copy. Afterwards three sleeps of up to 13 minutes ended with the light on: one on command, one where the Mac fell asleep by itself, and one more like that with a short wake in the dark in between. 1.3.61 has the same gap. Closing the lid and starting with the lid closed haven't been tried on this version, and no hang of WindowServer was provoked on the chip. New in it: a hang or a failed screen copy of WindowServer restarts the chip, as another program's already did, WindowServer gets an empty stand-in for a pipeline or texture the layer can't make, and the display wake waits for a queued colour change.

**1.3.62** has the next switch: `tvkside=1`, off by default, lets a player's video decode while WindowServer draws. With a 720p60 video, 50 to 57 pictures a second reached the screen, against about 18 without it. In two minutes of that video the Mac ran about 2 °C warmer with the switch on. The first try lost the chip: it sets bit 30 in its channel table while two channels work, and the driver took that for a fault. That is fixed. Without the switch everything is meant to work as in 1.3.61. Picture rates given for players in the versions below count decoded pictures, not those on the screen.

**1.3.61 has run on the test Mac for a few hours** (2027-01-01 and 02): the desktop, hardware decoding, display off and on, a 720p60 player alone (55 pictures a second) and beside an open browser (54 to 55), each of the two killed while drawing, OpenGL visibility queries, a start with `tvkaccelpipe=1`, and sleeps of 130, 10 and 5 minutes on the charger with the same desktop after each. In the last one the Mac woke by itself in between: the panel stayed dark then, and lit up at the full wake. New in it: many smaller fixes from a code review, and the Metal layer registers at most 8 video pictures with the chip again. With 40, a 720p60 player fell from 54.8 to 51.6 pictures a second. `keep-imports` has now been tried and didn't bring the speed back, so leave it off.

**1.3.60 has run on the test Mac for about two hours** (2027-01-01): the desktop, hardware decoding, display off and on, a player, and two sleeps of 4 minutes. New in it: the panel stays dark during a dark wake, `tvkaccelpipe=1` no longer crashes at the start, visibility queries outlive a borrowed command, shaders with too many inputs or outputs are refused, a submit can't lose a buffer's mapping to another thread, indices and indirect arguments are read only inside their buffers, the video engines come back when the chip starts again, and a wake is finished even if the chip wasn't running at the sleep.

**1.3.59 has run on the test Mac for a short time** (2027-01-01): the desktop, hardware decoding, display off and on, a 720p60 player on the chip beside an open browser (50 to 54 pictures a second and once 41, against 55 alone), each of the two killed while drawing, and a sleep of over two hours that included a dark wake. New in it since 1.3.53: `tvkplayer=1`, the chip's video decoder comes back by itself after a sleep, WindowServer can keep a playing video's pictures registered with the chip (`keep-imports`), and a program asks again when another one has the chip. Don't use 1.3.56: if the decoder was on when the Mac fell asleep, the chip didn't come back. macOS refused to load 1.3.57.

What the private build of this code did on the test Mac:

- **The GPU now draws the whole desktop.** WindowServer puts the picture together with our Metal layer, the chip copies it into one of four pictures in graphics memory, and the screen switches to it between two refreshes.
- **The chip ran at a quarter of its speed, and now it doesn't.** On this Mac the thermal block divides the core and shader clocks by 4 all the time, though the chip is cool. What sets it isn't known, probably the firmware. `tvkfull=3` takes the divider out. The chip's own rated clocks don't change.
- With the divider out, a window with blur that moves all the time ran at 54 to 58 pictures a second for 15 minutes, at 57 to 76 °C. With it, the same window ran at about 30. A plain window ran at about 57.
- If the chip can't have all the system memory you asked for with `tvksys`, the driver logs an error and doesn't start. It used to go on with less, and WindowServer crashed.
- No tearing was seen by eye with four pictures. With three it tore.
- 60 windows of 1000x700 stayed open with `tvkmove=1`. Without it WindowServer crashed at about 43.
- **It can start straight into the driver's desktop** with `tvkboot=1`, without a second login. After two bad starts in a row it leaves the chip alone and shows macOS's plain desktop. That way back was tried by setting the counter by hand, not with a real failure. See [accel-driver/README.md](accel-driver/README.md#starting-directly).
- Video now plays. Our own test program showed H.264 at 720p60 at 56 to 58 pictures a second, and 1080p60 at 57 in a window and 33 full screen. The processor decodes it. In Firefox 162, 720p60 on a bare page ran at about 55, but 1080p60 in a window only at about 5. On YouTube, switch off Ambient mode: it makes Firefox redraw much of the page for every picture. Without it, 720p60 ran at about 48 in a window and 29 full screen.
- **One more program can use the chip beside the desktop** with `tvkshare=1`. It is off by default. The desktop and the other program take turns, and each has its own memory table. Our test program ran 20,650 batches in a minute beside a moving blurred window with no wrong results. The window went from about 58 to about 30 pictures a second meanwhile. The program was also ended three times in the middle of its work, and the desktop kept running.
- The other program always gets a third of the graphics memory. It can now borrow up to two thirds while nobody else needs it. Before this, Firefox ran out during full-screen video and crashed. It may also hold 512 memory objects instead of 256 and move up to 192 MiB of pictures into normal memory instead of 96, and small buffers still get memory when its share is full. Without that, a Firefox build of ours aborted on its first page and later on YouTube.
- That Firefox build plays YouTube in H.264 at 720p60 for over a minute without a crash, but about 47% of the pictures were dropped, so roughly 30 a second were shown.
- **Firefox drew pages, video and WebGL on the chip beside the desktop, but only with test settings** that keep its drawing out of its sandboxed graphics process. An ordinary Firefox still draws with the processor.
- A compute job now tells the kernel extension which memory it uses. Before, the extension copied all mapped memory back after each one, about 50 ms. A WebGL cube at 800x500 went from 11 to 29 pictures a second. That goes through macOS's OpenGL, so it also needs the bridge that isn't in this copy.
- **The brightness slider and keys work** with `tvkbright=1`. An earlier version of this page said the level survives a restart. It didn't. A small login program now sets it again, but we have only seen that with the brightness at full. With `tvkscreensleep=1` the panel's light goes off when macOS turns the display off. Before, the last picture stayed lit.
- **Screen tints and colour profiles reach the screen** with `tvkcolour=1` and a small login program, see [accel-driver/README.md](accel-driver/README.md#brightness-and-colour).
- **Night Shift works**, slider, fade and schedule. macOS only offers it on this Mac with [FeatureUnlock](https://github.com/acidanthera/FeatureUnlock), which isn't part of this repo. macOS's tint doesn't reach our driver, so two small programs read the setting and make the tint. See [accel-driver/README.md](accel-driver/README.md#brightness-and-colour).
- **Sleep and wake work**, also by closing and opening the lid, with `tvkwake=1` and `tvklid=1`. The desktop came back in three real sleeps in a row, each time about 0.75 seconds after power returned. The first wake showed a garbled picture for a moment, the later two didn't. After the lid closes it takes about 90 seconds until the Mac is asleep. We tested with `sudo pmset -a hibernatemode 0` and on the charger only.
- The command memory of a program may now push its old pictures out of graphics memory. A video page lost drawing commands when its share was full.
- A short wake in the dark no longer makes the driver forget that the Mac is going to sleep. The screen stayed black after a long sleep. A sleep of 2 hours and 18 minutes with one such wake in it ended at the normal desktop (on the charger, one run, a test build of 1.3.55 with the same fix).
- A program that reads or writes outside its memory now loses only its own work. The chip is reset under it and the desktop keeps running (tested on the chip, 2026-12-31).
- Video in a browser draws faster: the memory behind each picture is reused. One 720p60 clip went from 28 to 39 to 47 pictures a second on the display.
- 3D textures and counting visibility queries work in the Metal layer.
- **The chip decodes H.264 video**, with firmware you fetch yourself ([Video decoder](#video-decoder)). Every picture we compared, up to 1920x1080, was identical to ffmpeg's. With `system,overlap`, 720p ran at about 82 pictures a second and an upscaled 1080p clip at about 43. That is about twice as fast as 1.3.38. [TeslaTube](https://github.com/theruvial/TeslaTube), our YouTube player, uses it too. It played 720p60 at about 51 pictures a second beside the desktop.
- With `tvkhold=2` a busy program slows the desktop less. A moving blurred window beside one ran at about 57 pictures a second, up from 40. The other program got about 40% less done.
- The Metal layer now takes BC1 to BC7 compressed pictures, 4x multisampling and more pixel formats.
- The Metal layer and the translator understand more of what macOS's own OpenGL sends: whole-number pixel formats, swizzled views, combined depth and stencil, and pictures turned over. **OpenGL itself is not in this copy**, because the bridge to it is under another licence (GPL-3.0).
- Our own small screen driver, TVKScreen, stands in for macOS's boot framebuffer.

Not proven on the chip:

- Hours of load, or a hot room, with the divider out. The driver puts it back at 85 °C and takes it out again once the chip has cooled down. Both happened for real during video tests with the fan at its slowest setting.
- Going back to the processor's path after a fault, and recovery from a stalled shader (`tvkrecover=1`). The chip was not made to fail. `tvkrecover` also doesn't save the page table of the `tvkmove` range.
- An ordinary app beside the desktop, more than two programs at once, a second screen and mode changes.
- Sleep on battery, sleep with hibernation, and a sleep of more than a few minutes.

**This published copy itself hasn't been run on the Mac.** It wasn't built there either; a private build of nearly the same code was, with the OpenGL bridge added and one more Firefox process name on the list for `tvkshare`. It passed the checks that run on a PC.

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
- Sleep has only been tried a few times, and other machines are untested. The memory addresses come from this one machine.
- Treat the new memory and display code as experimental. AI reviews of 1.3.3 and of the fixes after it (not run on the Mac) found problems with direct presentation, memory release and the swap script. Most of those were changed in 1.3.4. The last round of changes hasn't been reviewed again, and the kext's part of it has no test of its own.
- Still open: a failed close or unmap isn't retried.
- When something can't be made, the desktop gets a stand-in that draws nothing. A pass with a stand-in as a depth, stencil or colour picture is left out whole, so its real pictures keep their old contents.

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

Read the [installation notes](vulkan/install/README.md) first. `manage.sh` can stage 1.3.63 for a first install or upgrade 1.3.53. Check the loaded version after a restart.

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
| `tvklater=1` | With `tvkflip=1`: tell macOS a picture is done before the chip copies it for the screen. macOS can then start the next one about 1.8 ms sooner |
| `tvkshare=1` | Experimental, off by default. Let one named program (`firefox`, or a test program) use the chip beside WindowServer. Needs level 3, `tvkdesktop=1` and a working `tvksys`. A program can take an allowed name, so only use it on a Mac where you trust every program. A serious memory fault still stops the chip for both. `tvkshare=2` also lets that program import its own memory |
| `tvkplayer=1` | With `tvkshare=1`: a third place, for programs named `tvk-metal-*` such as a video player, so one of them can use the chip while a browser has the other place. Nobody new is let in. It takes 2 or 3 MiB more graphics memory and as much for sleep |
| `tvkside=1` | Experimental. With `tvkplayer=1`: a player's video channel stays on the chip beside WindowServer's, so decoding and drawing run at the same time instead of in turns. Programs that draw still take turns. A memory fault or a hang while both run stops the player |
| `tvkhold=2` | With `tvkshare=1`: the other program waits while the desktop draws and for this many milliseconds after (1 to 8), but never longer than 20 ms |
| `tvkvideo=1` | Experimental. Let root load firmware into the video engines and decode with `tvk-metal-video`, see [Video decoder](#video-decoder) |
| `tvkwake=1` | Experimental. Save the chip's state for system sleep, run the video BIOS's own start-up scripts at wake as nouveau does, and set the screen up again |
| `tvkidle=2` | Experimental. Slow the chip to a quarter of its clock when it has nothing to do. On the test Mac it was slowed about 80% of the time at idle, but we measured no drop in temperature |
| `tvkbright=1`, `tvkcolour=1`, `tvkscreensleep=1`, `tvkvblidle=1`, `tvklid=1` | Used by the screen driver, see [accel-driver/README.md](accel-driver/README.md#brightness-and-colour) |
| `tvkfull=3` | Take out the thermal clock divider once the chip has been below 80 °C for three seconds. It goes back at 85 °C until the chip has cooled down, before sleep, and until the next start if a reading makes no sense. Needs level 3 |
| `tvkfull=1` | Only let root take the divider out by hand with `tvk-raw --full 1`, then `--full 0`. It goes back after 120 seconds, and `--full 2` puts it back at once |
| `tvkboot=1` | Take the picture macOS's firmware left on the screen as proof that the display is where the driver expects it, if the accelerator add-on chose the direct start. See [accel-driver/README.md](accel-driver/README.md#starting-directly) |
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

## Video decoder

The chip's video engines need NVIDIA's firmware. It isn't in this repo and may not be passed on. This script downloads NVIDIA's own old Linux driver and takes the firmware out of it, for your own use. Read NVIDIA's licence first; the script shows the link.

```bash
python3 vulkan/video/fetch-video-firmware.py --out "$HOME/tvk-firmware"
```

Build the test program on the Mac:

```bash
cd vulkan/video && clang -O2 -Wall -I../core -I../backend tvkvideo.c decode.c h264.c vp4.c ../backend/tvk_iokit.c \
  -framework IOKit -framework CoreFoundation -o tvk-metal-video
```

With `tvkvideo=1` set, decode a raw H.264 file. `-` in place of the output name only measures the speed.

```bash
sudo ./tvk-metal-video decode "$HOME/tvk-firmware" clip.h264 /tmp/out 60
sudo ./tvk-metal-video decode "$HOME/tvk-firmware" clip.h264 - 600 0 system,overlap
```

The second line is the fast way. The `0` means no fixed rate. `system` puts the pictures in normal memory, `overlap` starts the next picture early, and `split` times each engine by itself.

To watch YouTube this way, see [TeslaTube](https://github.com/theruvial/TeslaTube).

Tried so far with the test program: four progressive H.264 clips from 400x300 to 1920x1080. Interlaced video and other codecs are not.

## Experimental switches

These are environment variables for programs that use the libraries. All are off unless set to `1`. WindowServer's environment can't be set, so for WindowServer an empty file in the folder of the Metal library switches some of them on.

| Variable | File for WindowServer | What it does |
|---|---|---|
| `TVK_INLINE_SUBMIT` | `inline-submit` | Submit a lone command on the thread that commits it |
| `TVK_EARLY_FINISH` | `early-finish` | Wake waiting threads before the finished command is cleaned up |
| `TVK_QUEUE_QOS` | `queue-qos` | Ask for a high priority for the two work queues |
| `TVK_LITERAL_FS` | `literal-fs` | Build small fragment shaders that read constants at fixed places |
| `TVK_NORMALIZED_FS` | `normalized-fs` | Leave out sampler checks where no bound sampler needs them |
| `TVK_STATE_REUSE` | `state-reuse` | Don't send state the chip already has |
| `TVK_LIGHT_SUBMIT` | `light-submit` | Do less work around each submit |
| `TVK_GROUP_TEX=N` | `group-tex-N` | Start up to N (2 to 15) texture reads before using the first. 4 was best |
| `TVK_LAZY_FLUSH` | `lazy-flush` | Flush the chip's caches only when something changed |
| `TVK_CHIP_READS` | `chip-reads` | Let the chip fetch large changed window and video pictures itself, without the processor copying them. Needs `tvkimport` |
| `TVK_KEEP_IMPORTS` | `keep-imports` | WindowServer only: keep the pictures of a playing video registered with the chip instead of registering each one again. Works best from TVKGPU 1.3.56, older versions allow eight |
| `TVK_WIDE_HALF` | `wide-half` | Keep `half` numbers at 32 bits. The last bit of a color can differ |

The measured desktop above ran with all of these except `TVK_WIDE_HALF`. Most of their gains weren't measured one by one.

These passed checks on a PC and gave no proven gain on the test Mac: `TVK_PASS_TABLES`, `TVK_TILE32`, `TVK_CONST_INDEX`, `TVK_NO_DRAW_TIMESTAMPS` (only matters in watch builds).

The Metal layer is built with a retry that frees idle memory and tries again when a request fails. `TVK_PRESSURE=0 bash build-on-mac.sh metal` leaves it out.

A `TVK_WATCH=1` build is for debugging only. Besides logging, it opens `patch-N.dylib` files that root places in `/Library/GPUBundles/tvk/`, into the running program. Don't use such a build otherwise.

## How it was made

Thea Arcadia runs the project. Most of the code was written with AI assistants (Claude, Codex and Muse) and tested on the real MacBook. The chip knowledge comes from open source drivers, mainly nouveau. `accel-driver/` is adapted from NullMoth's GPL driver. No code from Apple's or NVIDIA's own macOS drivers is included.

## Licence

TeslaMetal's own code is MIT, except `accel-driver/`, which is GPL-3.0-only. The shader translator is GPL-2.0-or-later or LGPL-3.0-or-later, your choice. [CREDITS.md](CREDITS.md) lists every part.
