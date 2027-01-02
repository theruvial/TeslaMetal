# TVKGPU 1.3.63 on MacBook7,1

Use a spare MacBook7,1 with macOS 12.7.6. A bug can crash the Mac.
The driver accepts unchecked GPU commands. A program with access could
read or change memory it shouldn't. Use only a trusted build and trusted
programs. Keep the Mac awake and close driver clients before changing files.

Keep a separate way to boot with `tvkoff=1` and a way to reach the disk
from recovery. That boot argument stops the driver from starting. The
extension may still be loaded. After a device loss, restart with the driver
disabled before changing anything.

## Experimental sharing in 1.3.63

Leave tvkshare absent for the original single-client behavior. With tvkgpu=3,
tvkdesktop=1 and a working tvksys allocation, tvkshare=1 reserves a second
VM for one named console app. Mode 2 also permits caller-task imports.
tvkplayer=1 adds a third one, only for programs named tvk-metal-*.
tvkside=1 on top of that keeps such a program's video channel on the chip beside
WindowServer's. Without it they take turns.
Do not combine with tvkconsole. Type 1 is disabled while sharing. The
matching accelerator and plug-in check TVKShare before admitting firefox.
Keep this off until hardware isolation and power transitions are verified.
Remove tvkshare and reboot to revert.

## Normal install or upgrade

Run from the repository root. Build as a regular user.

```bash
bash build-on-mac.sh kext
bash vulkan/install/manage.sh upgrade
```

The preview just prints the plan. For a first install use `install` in
place of `upgrade` in both commands that run `manage.sh`. First install
requires no installed or loaded TVKGPU. Upgrade requires **1.3.53** on
disk. If TVKGPU is loaded, it must also be 1.3.53.

```bash
sudo bash vulkan/install/manage.sh upgrade --apply
```

Apply checks the Mac model, OS, bundle ID, signature and staged version.
The build uses an ad hoc signature. This check can't tell you who made it.
The script stages a root-owned copy under `/Library`. For upgrades it moves
the old bundle to a new `/Library/TVKGPU-backup-1.3.53.XXXXXXXX/` directory.
**Save the printed path.** If the replacement rename fails, the script
tries to put the old bundle back.

With 1.3.53 running, the script changes files on disk only. Otherwise it
requests a load. A failed load can leave 1.3.63 installed. Check the files
before trying again. The scripts never unload the running driver, change
boot settings or restart the Mac.

The extension lacks an Apple developer signature. macOS needs relaxed
System Integrity Protection (SIP) settings and may require approval in
Security & Privacy. Approval, rebuilding the kernel collection and first
install have not been verified with these public scripts.

## Test machine only

`swap-kext.sh` is a separate way to replace an installed 1.2.0 or one of the
later versions named in the script (up to 1.3.62) on a dedicated test Mac. **SIP bit `0x200` turns off user
approval for kernel extensions across the machine.** Software with install
privileges could load a malicious extension without an approval prompt.
That code could read or change any memory and take control of the Mac.

The script only accepts the test machine's recorded `csr-active-config`
value of `0x0a03`, which relaxes other protections too. It checks the
stored value. That alone cannot prove which settings are active.
Leave this script alone on a Mac that needs those protections.

```bash
bash vulkan/install/swap-kext.sh
sudo bash vulkan/install/swap-kext.sh --apply
```

The first command previews the plan. Apply saves the old bundle and
`AuxiliaryKernelExtensions.kc` in the printed backup directory. It replaces
the bundle and uses `kmutil` to build a new auxiliary collection with
`org.thea.TVKGPU` and those of our other drivers that the old one held. It
checks for one TVKGPU entry with version 1.3.63 and that none of the others is
missing. There is no script for the way back: restore the bundle and the
collection from the backup directory together.
Other third-party extensions may be absent from the new collection.
Do not use it if you need them to boot. It attempts to restore the old
files on failure. Power loss can interrupt either script.

## Restart and recovery

After a successful change, restart manually. Check what actually loaded
before running the [driver tests](../../README.md#running).

```bash
kmutil showloaded | grep -F org.thea.TVKGPU
```

Expect one match with `(1.3.63)`. If it is missing or different, stop.
Keep the backup. Use the disabled boot entry or recovery to inspect the
installed files. To move a bundle aside when TVKGPU is **unloaded**, run

```bash
bash vulkan/install/manage.sh remove
sudo bash vulkan/install/manage.sh remove --apply
```

Removal moves the bundle to a fresh directory under `/Library`. It does
not rebuild the kernel collection. To undo an upgrade, restore the saved
`TVKGPU.kext` to `/Library/Extensions/` with its original ownership and
permissions. After a swap, also restore the matching
`AuxiliaryKernelExtensions.kc` to `/Library/KernelCollections/`. Use the
exact backup path. Check the loaded version again after restarting.

## Offline checks

`python -B vulkan/install/check.py` runs temporary copies of both scripts
with fake host tools and disposable files. It checks staging, refusal,
backup and rollback. It cannot test macOS approval, the real collection
format or whether the Mac boots.
