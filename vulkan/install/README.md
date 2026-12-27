# TVKGPU 1.1.0 to 1.2.0 on Misty

Use a trusted tree and build the kext first as a regular user. Keep a known
disabled recovery boot available. Stop experiments, close driver clients and
keep the system awake. Do not upgrade following a device loss. Use the
disabled restart and recovery instructions in the top-level README instead.

```bash
bash build-on-mac.sh kext
bash install/manage.sh upgrade
sudo bash install/manage.sh upgrade --apply
```

The preview makes no changes or host checks. Apply accepts only the known
Mac model and OS, the old installed bundle ID and version, and a verified
1.2.0 replacement. Record the printed backup directory. A staged bundle
under /Library is checked again after ownership and permissions are set.
Only then does the script move the old bundle to a fresh private
`/Library/TVKGPU-backup-1.1.0.XXXXXXXX/` and rename the replacement into
/Library/Extensions. If the second rename fails it attempts to restore the
old bundle. Interruption by power loss cannot be handled by a shell trap.
Check both locations before continuing after any failure. Do not rerun
apply blindly. Staging directories may remain after failure.

With 1.1.0 loaded, upgrade **only replaces the files on disk**. It never
requests a load or unload in that case. Without a loaded copy it requests
a load, which may require approval. Check Security & Privacy for an Allow
prompt and use the intended boot entry for the restart. Approval timing,
collection rebuilding and a single restart are unverified. Verify the actual
loaded version before using new boot options or running the staged tests.

```bash
kmutil showloaded | grep -F org.thea.TVKGPU
```

Expect exactly one match with (1.2.0). If the old version persists, stop.
Keep the backup and use the disabled recovery boot. To request approval
when neither version is loaded and the expected new copy is on disk, run

```bash
sudo kmutil load -p /Library/Extensions/TVKGPU.kext
```

To revert, boot disabled and verify that neither version is loaded. Use
the documented removal command to move the installed replacement aside.
Confirm the installed path is absent. Restore the recorded 1.1.0 bundle
using the exact backup path, without wildcards. Preserve root ownership.
Verify the restored bundle and loaded version after restart. The original
1.0.0 class collides with TVKStub, so keep TVKStub unloaded.

The PC check `python -B install/check.py` runs a temporary copy of the
script against disposable file fixtures. It substitutes fake host identity,
privileges, loaded state, signing, plist reads, copy, permissions and rename
failure. It does not change host configuration or prove macOS approval.
