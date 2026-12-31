# Video firmware start-up

This installs the root start-up step that loads the GeForce 320M video-engine
firmware at every start, so a decoding process can assume the engines are
already running. It is independent of the desktop start path: a failure here
never counts toward desktop fallback, and nothing here reboots the Mac or
changes boot arguments.

## The two firmware sets

- Engine firmware `nvaf_fuc084` (66048 bytes), `nvaf_fuc085` (50688) and
  `nvaf_fuc086` (16128) runs on the video engines. Only root may hand it to
  the kext, through selector 3, from a program named exactly
  `tvk-metal-video`, with boot argument `tvkvideo=1`.
- Per-codec firmware `vuc-h264-0` (6400 bytes) is read by the decoding
  process itself (Patina's media process reads
  `/Library/TVK/video/vuc-h264-0`) and copied into its own GPU buffer.

The firmware is NVIDIA's, extracted from NVIDIA's Linux driver 325.15 by
`vulkan/video/fetch-video-firmware.py`. It is never committed to this
repository and the installer never downloads it. Fetch it yourself first:

```bash
python3 vulkan/video/fetch-video-firmware.py --out ~/tvk-firmware
```

There is no signature or hash check at load time, only exact sizes, so who
can write these files controls code the engines run. That is why the
installed copies are root-owned and not writable by anyone else.

## Install

Dry run first; it verifies the four exact sizes and prints the plan:

```bash
bash vulkan/install/video-load-install.sh ~/tvk-firmware
sudo bash vulkan/install/video-load-install.sh ~/tvk-firmware --apply
```

Apply requires root on a MacBook7,1 running macOS 12.7.6. It installs:

| Path | Owner/mode | Why |
|---|---|---|
| `/Library/TVK/video/nvaf_fuc084` etc. | root:wheel 600 | Only the root loader reads engine firmware |
| `/Library/TVK/video/vuc-h264-0` | root:wheel 644 | The decoding process reads it as the user |
| `/Library/TVK/tvk-metal-video` | root:wheel 755 | The loader; the name is the kext's root gate |
| `/Library/TVK/tvk-video-load.sh` | root:wheel 755 | The daemon wrapper that retries until the kext answers |
| `/Library/LaunchDaemons/local.tvk.video.plist` | root:wheel 644 | RunAtLoad root daemon, log `/var/log/local.tvk.video.log` |

The loader is built at install time from `vulkan/video/tvkvideo.c` and
friends, compiled as the user who ran sudo (never as root), so no binary is
shipped and the loader matches this source tree. To use a loader built
earlier instead, pass `--loader PATH`; it is installed under the required
name regardless of its current name.

Replaced files are backed up first to a printed
`/Library/TVK-video-backup.XXXXXXXX` directory; on failure the installer
restores them and re-bootstraps the previous daemon. The daemon is
bootstrapped immediately, so it also runs once at install time.

`tvkvideo=1` must be a boot argument or the kext refuses the load. The
installer only warns if it is not seen in `kern.bootargs`; setting it (and
restarting) is a separate, manual step.

## Behaviour at start

`local.tvk.video` runs `/Library/TVK/tvk-video-load.sh` as root at load.
The wrapper checks the boot argument and the four exact firmware sizes,
then runs `tvk-metal-video load /Library/TVK/video`, retrying for up to
180 seconds while the kext/chip is not ready yet. "Already on" is success.
It logs plainly to `/var/log/local.tvk.video.log`.

If a hung engine has latched video off until restart, the wrapper logs the
refusal and stops retrying; it does not fight the latch. A restart clears
the latch and the daemon loads the firmware again. Firmware problems
(missing or wrong size) also stop immediately rather than retry.

## Off and remove

```bash
bash vulkan/install/video-load-remove.sh status
sudo bash vulkan/install/video-load-remove.sh off --apply
sudo bash vulkan/install/video-load-remove.sh remove --apply
```

Both are dry-run without `--apply` and idempotent. `off` boots the daemon
out and removes its plist, leaving firmware and loader in place. `remove`
also deletes the wrapper, loader and `/Library/TVK/video/`, first copying
what it removes to a printed `/Library/TVK-video-removed.XXXXXXXX`
directory. `/Library/TVK` itself and the log stay, since other TVK pieces
share them. Neither command stops already-running engines; loaded firmware
stays loaded until restart or a root stop (`tvk-metal-video stop`).

## Undo

Run `remove --apply`, or restore the printed install backup by hand. To go
back to no start-up load at all, removal plus a restart is enough; the
engines simply stay off until something loads them.

## Offline checks

`python3 -B vulkan/install/video-load-check.py` exercises disposable
copies of the scripts with stubbed macOS tools: dry run, wrong-size
refusal, install, rollback on bootstrap failure, off/remove, and the
wrapper's retry, already-on and latch behaviour. It cannot verify launchd
timing, the real kext gate, boot-argument visibility, or engine start on
hardware.
