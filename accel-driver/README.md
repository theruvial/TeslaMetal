# accel-driver: the add-on that lets WindowServer see the GPU

Three parts, on top of the kernel extension and Metal layer in the rest of this repo:

- `kext/` builds **TVKAccel**, a second kernel extension. It announces the 320M to macOS's accelerator family and gives it a display pipe.
- `plugin/` builds **TVKAccelMetal**, the bundle macOS's Metal loads. It hands the work to `libTVKMetal.dylib`.
- `screen/` builds **TVKScreen**, a small screen driver that takes over the running picture. It sets no clock, mode or output.

> **This is the most experimental part of TeslaMetal.** It has frozen and panicked the test Mac. It uses Apple's private kernel classes and only accepts macOS 12.7.6 (21H1320) on a MacBook7,1. Use a spare Mac that holds nothing you'd miss.

## Where it stands (2026-12-30)

In the private tree, on the test Mac, the GPU draws the whole logged-in desktop through this add-on, seen on the MacBook's own display.

- A plain moving window ran at about 53 to 56 pictures a second and one with blur at about 34. No tearing was seen by eye.
- macOS is told there is a hardware pointer. The add-on lays it over the finished picture with the processor.
- The brightness slider and keys and screen tints work, confirmed by eye on 2026-12-31.
- System sleep works, also by closing the lid (`tvklid=1`, and `tvkwake=1` for the main driver). Mode changes and a second screen don't work or are untested.

This published copy has passed its PC tests only. **It hasn't been built or run on a Mac.**

## Licence

This folder is **GPL-3.0-only** ([LICENSE](LICENSE)), unlike most of the repo. Much of it is adapted from [NullMoth's macOS NVIDIA driver](https://github.com/nullmoth/nvidia-macos-driver), Copyright (c) 2026 NullMoth Systems, revision `9b26f2568be635f99f492371d9d409112d43a1a7`. We changed it for the GeForce 320M and Monterey in December 2026. Files that follow NullMoth's code say so at the top.

The class declarations it builds against are NullMoth's files and aren't hosted here. `fetch-nullmoth.sh` downloads them and checks each one. NullMoth's `docs/PROVENANCE.md` (item P5) says their layouts were read from Apple's kernel binaries, and that reading those is outside Apple's licence apart from interoperability rights. Read that before you fetch them.

## Building

Run on the Mac, in this folder. It needs the command line tools with `MacOSX12.3.sdk`.

```bash
bash fetch-nullmoth.sh
bash build.sh
```

`build.sh` makes a new `build/` folder and stops if one exists. It loads nothing.

## Installing

Install TVKGPU first ([instructions](../vulkan/install/README.md)). `install.sh` and `remove.sh` only preview without `--apply`. They refuse any other Mac, macOS build or `csr-active-config` value than our test machine's.

```bash
bash install.sh
```

```bash
sudo bash install.sh --apply
```

The script needs `/Library/GPUBundles` to exist. It does not copy the Metal layer. The plug-in loads it from `/Library/GPUBundles/tvk/`, so put `libTVKMetal.dylib`, `libtvk_m2v.dylib` and `libvulkan_tesla.dylib` from the repo's `build/` there, owned by root.

Restart once without either argument below, then add them one at a time.

| Boot argument | Meaning |
|---|---|
| `tvkaccel=1` | Start the TVKAccel service |
| `tvkaccelmetal=1` | Also let Metal load the plug-in |
| `tvkaccelpipe=1` or `2` | Allow a display pipe. Level 2 also copies frames to the screen. See [DISPLAY.md](DISPLAY.md) |
| `tvkflip=1` / `tvklate=1` | The chip copies finished pictures, see the main README and [DISPLAY.md](DISPLAY.md) |
| `tvkscreen=1` | Let TVKScreen take the screen instead of the boot framebuffer. Build and install it with `screen/build.sh` and `screen/install.sh` |
| `tvkgl=1` | Name the renderer of the OpenGL that Apple ships on top of Metal |
| `tvklink=1` | Turn on linked functions and stitched libraries in the Metal layer. Core Image uses both |
| `tvkboot=1` | Connect the screen before WindowServer starts, see [Starting directly](#starting-directly) |
| `tvkscript=1` | Leave that to a start script of your own. Wins over `tvkboot=1` |
| `tvkstartlog=1` | Log how WindowServer starts on the add-on |
| `tvkoff=1` | Keep all drivers off |

`sudo build/tvkaccelprobe` shows whether Metal found the device.

## WindowServer

Both switches start off after every boot and need root.

```bash
sudo build/tvkacceldesktop pipe
```

```bash
sudo build/tvkacceldesktop on
```

Other commands. All need root.

| Command | What it does |
|---|---|
| `tvkacceldesktop beam` / `nobeam` | Wait for the right moment in the screen refresh before each copy. Stops tearing. **Off by default** |
| `tvkacceldesktop fill` / `nofill` | Put the newest frame into each picture WindowServer locks. On by default |
| `tvkacceldesktop trace N` | Describe the next N frames in the kernel log |
| `tvkacceldesktop pipeonce` / `machineonce` / `cancel` | Experiments that answer one mode question differently. Neither query arrived in testing |
| `tvkphoto OUT.bgra` | Save what the screen memory holds, 1280x800 BGRA. Screenshots can differ from it |

`tvkaccelrows=1` is an experimental boot argument that compares rows and only copies changed ones. It hasn't been timed on a Mac.

The plug-in also sets `CA_DISABLE_GENERIC_SHADERS` in WindowServer, because shapes went missing while Core Animation's stand-in shader was in use (the cause is inferred).

WindowServer then has to be restarted, which **logs you out**. TVKGPU also needs `tvkdesktop=1`. Getting WindowServer to load the plug-in took more on our test Mac: library signature checks turned off (`amfi_get_out_of_my_way=1`) and a changed sandbox profile. Turning those checks off lets untrusted code load into system programs. The sandbox steps aren't in this repo.

## Brightness and colour

These boot arguments are for TVKScreen. All are off unless set to `1`.

| Boot argument | Meaning |
|---|---|
| `tvkbright=1` | Offer macOS a brightness control, so the slider and the keys change the panel's light |
| `tvkscreensleep=1` | Turn the panel's light off when macOS turns the display off |
| `tvkcolour=1` | Accept colour tables from the login program below |
| `tvkvblidle=1` | Stop the refresh timer when nobody asks for it. On the test Mac it never did stop, and did no harm |
| `tvklid=1` | Tell macOS that closing the lid may put the Mac to sleep, 15 seconds after a start or wake. Without it nothing happens when the lid closes |

macOS doesn't hand its colour table to a driver like this one. A small program in your login session reads the table twice a second and passes it on. Run this without `sudo`:

```bash
bash colour/follow.sh on
```

`follow.sh off` removes it again. `build/tvkcolour tint 1 0.8 0.6 10` tints the screen for ten seconds.

**Night Shift** needs one more program. It runs as root, because only root can read the setting, and copies on/off and strength into a small file. The login program above makes the tint from it. macOS must offer Night Shift first, on this Mac with [FeatureUnlock](https://github.com/acidanthera/FeatureUnlock).

```bash
sudo bash colour/nightshift.sh on
```

`sudo bash colour/nightshift.sh off` removes it again.

**Brightness after a restart:** the firmware starts at its own level. This installs a login program that saves the level when you log out and sets it again. It uses the private call behind macOS's own slider, the way [Hammerspoon](https://github.com/Hammerspoon/hammerspoon) does. We have only seen it work with the brightness at full.

```bash
sudo bash tools/bright-install.sh
```

`sudo bash tools/bright-install.sh remove` takes it out.

## Starting directly

With `tvkboot=1`, `tvkaccelmetal=1` and `tvkaccelpipe=2` the kernel extension connects the screen itself, so WindowServer starts once and there is no second login. It turns the desktop on only after root has run `tvkacceldesktop rules`, which says that WindowServer's sandbox lets it reach TVKGPU. That has to happen before WindowServer starts, for example from `/etc/rc.server`. Without it the desktop stays off.

- Every direct start is counted in the NVRAM variable `tvk-boot-starts`. A WindowServer that runs for a minute sets it back to 0. After two bad starts in a row the add-on doesn't connect, and macOS shows its plain desktop. `sudo nvram -d tvk-boot-starts` clears the count.
- `ioreg -r -c TVKAccel -d 1 | grep TVKBoot` shows what happened: `direct`, `script`, or `fell back` with the reason.
- The guard (`kext/TVKBoot.h`, `kext/TVKBootWay.h`) follows NullMoth's and is GPL-3.0-only. TVKGPU, which is MIT, doesn't contain it. It only reads the finished answer, the number `TVKBootWay` in the registry root. No answer counts as no.

## Tests on a PC

Needs Python, clang and lld, with `CLANG_BIN` set to their folder, and Git Bash on Windows. `tests/frames/run.py` runs the frame code against stand-ins.

```bash
python -B -m unittest discover -s tests
```
