# accel-driver: the add-on that lets WindowServer see the GPU

Two parts, on top of the kernel extension and Metal layer in the rest of this repo:

- `kext/` builds **TVKAccel**, a second kernel extension. It announces the 320M to macOS's accelerator family and gives it a display pipe.
- `plugin/` builds **TVKAccelMetal**, the bundle macOS's Metal loads. It hands the work to `libTVKMetal.dylib`.

> **This is the most experimental part of TeslaMetal.** It has frozen and panicked the test Mac. It uses Apple's private kernel classes and only accepts macOS 12.7.6 (21H1320) on a MacBook7,1. Use a spare Mac that holds nothing you'd miss.

## Where it stands (2026-12-29)

In the private tree, on the test Mac, macOS's login screen was drawn by the chip through this add-on, at about 112 ms of chip time per frame. We checked it in screenshots, not by looking at the display. A logged-in desktop, sleep, mode changes and a second screen are untested.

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
| `tvkoff=1` | Keep both drivers off |

`sudo build/tvkaccelprobe` shows whether Metal found the device.

## WindowServer

Both switches start off after every boot and need root.

```bash
sudo build/tvkacceldesktop pipe
```

```bash
sudo build/tvkacceldesktop on
```

WindowServer then has to be restarted, which **logs you out**. TVKGPU also needs `tvkdesktop=1`. Getting WindowServer to load the plug-in took more on our test Mac: library signature checks turned off (`amfi_get_out_of_my_way=1`) and a changed sandbox profile. Turning those checks off lets untrusted code load into system programs. The sandbox steps aren't in this repo.

## Tests on a PC

Needs Python, clang and lld (`CLANG_BIN` or `PATH`), and Git Bash on Windows.

```bash
python -B -m unittest discover -s tests
```
