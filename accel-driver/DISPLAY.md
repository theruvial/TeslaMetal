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

No screen mode, clock or display register is touched. The boot framebuffer is never released. The copy refuses anything but BGRA at exactly the screen's size.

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
