# The screen path

TVKAccel gives the accelerator family a display pipe for the boot framebuffer, so WindowServer has somewhere to send finished frames.

## Switch

Two steps, so that nothing connects while booting:

1. The `tvkaccelpipe=1` or `2` boot argument, with `tvkaccel=1 tvkaccelmetal=1`, picks the level. By itself it connects nothing.
2. `sudo build/tvkacceldesktop pipe` connects the screen on the running system. Only a restart disconnects it.

| Level | What it does once connected |
|---|---|
| 1 | The family looks for framebuffers and creates pipes. Every transaction is left to Apple's base class. |
| 2 | Also publishes `IOAccelDisplayPipeCapabilities` and copies each finished frame onto the screen with the CPU. |

No screen mode or clock is touched. Without `tvkflip=1` no display register is written either. The boot framebuffer is never released. The copy needs a 1280 by 800 screen.

## Pictures the chip puts together (`tvkflip=1`)

WindowServer hands over a finished picture as a screen transaction. TVKGPU checks that nothing has drawn over it, and the chip copies it into one of four places in graphics memory. The add-on lays the pointer over it there. A kernel thread waits for the pause between two refreshes, then gives the display engine the new address.

- Four places are needed. The panel can still read the one it left for a moment after a switch, so that one rests for 18 ms. With three, the picture tore at about 56 pictures a second.
- `tvkacceldesktop noshow` stops the switching until a restart and leaves the last picture on the firmware's own place.
- With `tvklate=1`, a picture that only the screen needs is not written to normal memory. A program that reads such a surface behind our back would see old contents.

## How a frame reaches the screen

WindowServer locks a surface, draws into it with the processor, unlocks and swaps. The add-on copies the locked pixels at the unlock and copies the newest frame to screen memory on its own thread. Over blurred areas WindowServer shapes a small surface to just the changed parts. Those strokes are painted onto the newest frame. Whether a surface is a whole frame is decided by its shape, not its buffer size.

With `beam`, the copy waits until it can't cross the line the screen is reading. In a test of the copies, 1747 of 2493 tore without the wait and none of 714 with it for solid windows, and 28 of 698 for a see-through one. The log interval may account for most of those 28 (inferred).

## A crash worth knowing about

The first version panicked the test Mac at startup with `tvkaccelpipe=2`, writing near address zero in `IOAccelDisplayPipe::init`. The likely cause, not confirmed, is that the family was handed a null resource object and stored it unchecked. Resource and memory requests now get real objects.

## Watching a test

A panic can lose the Mac's own log, so keep a live copy on another computer before you connect:

```bash
ssh user@testmac "log stream --style compact --predicate 'eventMessage CONTAINS \"TVKAccel\"'" > pipe.log
```

The last `TVKAccel step N:` line names the call that was running if it dies.

## Where it came from

The pipe class, display machine and framebuffer hand-over follow `NVDisplayPipe`, `NVDisplayMachine` and `NVAccel` in NullMoth's `kexts/NVRM/accel/` (GPL-3.0-only, revision `9b26f256`). `kext/Frame.h` is ours.
