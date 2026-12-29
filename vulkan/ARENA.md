# Graphics memory (kext 1.3.9)

The driver takes its "video memory" from the RAM the firmware sets aside for the GPU. `tvkmb` picks how much. Offsets below are in MiB from the start of that stolen memory.

| `tvkmb` | Range used | Note |
|---|---|---|
| 16 or unset | 64 to 80 | |
| 32 | 64 to 96 | |
| 64 | 64 to 128 | |
| 96 | 64 to 160 | Needs level 3 and a working `tvksys`. Otherwise it stays at 32 |

When no unbroken run is free, a tiled picture can use scattered 64 KiB chunks. Linear buffers still need a run. `tvkscatter=0` turns this off and `tvkscatter=2` forces it, for testing.

## Using 96 to 160 is a gamble

**Nothing in this repo proves that nobody else uses that range.** We only know where the screen's picture sits and what the firmware had pointed at on one MacBook7,1.

Before it first writes there, the kext reads the whole range twice and refuses if a single byte differs (`TVKGPU: arena [..) samples .. stable|refused` in the log). That can't see a change that was undone between the two reads, or memory that is owned but idle. On the test Mac the check passed every time we ran it.

If you don't need the space, leave `tvkmb` at 32.
