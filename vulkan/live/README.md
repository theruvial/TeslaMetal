# Spinning cube

Start **after** all off-screen checks pass, from Terminal in the logged-in
desktop session. Use a trusted extracted tree, including the build directory.
The app loads the local ICD relative to this directory. Running an arbitrary
ICD as root gives it full control of the machine. TVKGPU 1.0.0 only accepts
root in the opening task. The app checks effective UID and window visibility.
SSH also worked on Misty while the desktop user was logged in. Headless
operation is unverified. No Metal device is required.

```bash
sudo build/tvk-live --seconds 10 --size 640x480 --capture cube.rgba
```

Defaults are ten seconds at 640x480 and 60 fps without a capture.
Use the matching 1.2.0 library, including when running on an older kext.
The ICD now offers immediate presentation alongside FIFO. The cube selects
immediate and schedules frames on a monotonic clock. This avoids the old
display-link wait, which may have limited throughput on Misty. The cause of
the measured 30 fps ceiling has not been verified. `--fps 0` removes the
app limit. Core Animation may still throttle or coalesce frames. The reported
fps counts successful presents. Panel refresh is a separate measurement.

```bash
sudo build/tvk-live --fps 0 --size 1024x640 --seconds 30
sudo build/tvk-live --resize-test
sudo build/tvk-live --soak --seconds 600
```

`--resize-test` requests four changes after the first present, starting
at 320x240 (480x320 if already there), then 640x480, 384x288 and 512x384.
Each step rebuilds the swapchain, checks exact extent, image count and
distinct handles, acquires a valid index and requires a successful frame
through present. Expect four JSON resize lines and a final resizes count
of four. Early close or timeout fails the test. These checks do not
inspect displayed pixels. Avoid manual resizes during the sequence.

`--soak` defaults to one hour unless given `--seconds`. Every ten
seconds it flushes a JSON line with elapsed time, completed frames and
process RSS in bytes. A blocked frame can delay a sample. Missed intervals
are skipped. RSS excludes separately allocated kernel pages.

Capture writes the first
presented render target as tightly packed RGBA8 rows, top row first, without a
header. The path must be new. At 640x480 expect 1,228,800 bytes. This verifies
neither pixels nor panel output. Start small and try resizing down first.
Closing ends the run. A requested capture without a presented frame fails.

The two swap images are linear. A tiled color attachment and D32 depth target
keep linear pitch and depth out of the same framebuffer. Each submission copies
the rendered color into the acquired image. The optional readback copies the
same source to a temporary host-visible buffer. Resize discards all old images
first. Large sizes can exhaust the 15 MiB shared pool and exit with an error.
Tiled color, depth and indexed rendering are experimental on this GPU. A fault
may require reboot. Stop on the first failure and preserve diagnostics.

The last stdout line is JSON. Frame time covers acquire through return from
present, excluding event dispatch, resize, capture file I/O and cleanup.
Record, submit, GPU fence wait, IOSurface copy and presentation times are
**totals** in milliseconds for presented frames. Synchronous drivers may spend
GPU time in submit. GPU image transfers are part of submission and wait.
Acquisition and setup contribute to frame time outside these five totals.
With instrumentation, present_ms excludes copy_ms. The new present_total_ms
measures the entire Vulkan present call, including both. Do not add it to
the other totals. The detail_samples count covers these present_ms components.

| JSON total | Interval |
|---|---|
| prepare_ms | IOSurface allocation or replacement, use check and lock |
| pace_ms | Wait for a display tick, if needed |
| commit_ms | Layer update, transaction commit, flush and tick sampling |

copy_ms includes unlock. None of these intervals measures panel scanout.
The optional TVK_TIMING_V2_FD pipe carries five native uint64 nanosecond
durations per completed present in copy, present, prepare, pace, commit
order. Older apps and ICDs can exchange the first two via TVK_TIMING_FD.
Without instrumentation, copy_samples is zero and present_ms includes
the entire Vulkan present call. elapsed_ms and fps measure the successful
run loop including event pumping, resize, frame cleanup and capture I/O.
Initial window setup and final teardown fall outside elapsed_ms.
fps_limit records the requested cap. throttle_ms measures app sleeps outside
present. pace_ms remains the driver's wait inside present, normally negligible
in immediate mode.

The first Mac run with 1.0.0 recorded 120 frames over 20 seconds at 640x480.
The submitted work took 130.86 ms per frame, copy 3.91 ms and present
30.48 ms excluding copy. The earlier split cannot distinguish display wait
from allocation and commit costs. The original FIFO path always waited for a
fresh tick after copying. The current FIFO path accepts any tick since the previous
flush, never accumulating multiple credits. It still allocates a fresh
surface for every published frame, preventing writes during delayed
compositor use. User-space SSSE3 shuffles four pixels at a time on Core 2,
with scalar handling for short rows and tails. The static vertex buffer is
unmapped after initialization. The index buffer stays mapped because the
Tesla submit path reads its contents into the command ring each frame.
The camera uniform remains mapped for per-frame updates. These changes
can be tried with the installed 1.0.0 via the live build alone. Their impact
on Misty still needs measurement.

RSS values are process resident bytes
before the loop and before teardown, zero on measurement failure. They include
AppKit, allocations and caches. A null first_error indicates normal completion.

The checked-in shader words are generated by `python -B live/shaders.py`.
The GLSL equivalent is in its docstring. Run `python -B live/check.py` on the
PC to check regeneration, geometry, projection, arguments and Mach-O imports.
Cross compilation uses build-tools/standins for C, POSIX and dlfcn, the
Foundation/AppKit/QuartzCore declarations from window/standins.h and
live/standins.h for task_info, the resize mask, NSSize, NSMakeSize and
NSWindow setContentSize:. No shim enters the SDK build.
