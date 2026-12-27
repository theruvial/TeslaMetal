# Misty off-screen probes

Run after 1–12, before opening the cube. From the trusted build root containing build/libvulkan_tesla.dylib, use a terminal in the logged-in session. The loaded 1.0.0 kext requires root. These probes use the Vulkan 1.0 API through the same direct ICD lookup as tests 8–11.

Run one command at a time. Save stdout as JSON lines. Stop at the first failure or timeout. If the device is lost, collect STATUS per the main README and reboot before further GPU work. The estimates below are qualitative inferences from the command and memory paths. Even a low-risk probe can lose the device.

```bash
sudo build/tvk-features
sudo build/tvk-features uniform
sudo build/tvk-features indexed
sudo build/tvk-features tiled
sudo build/tvk-features image-copy
sudo build/tvk-features depth
sudo build/tvk-features texture
```

The first command runs the five low-risk tests. A single exact name selects just that test. Each command prints one result per attempted test and exits nonzero on failure.

| Name | Loss risk | New work and expected pixels |
|---|---|---|
| large | Low | Test 11 shaders at 640×480. Red left, blue right. |
| attributes | Low | Second vec4 vertex input. Two triangles form a cyan and magenta left half. |
| blend | Low | Source alpha 1/3 over opaque blue. Expect RGBA 85,0,170,255 on the left. |
| repeat | Low | Reuse the linear target with a new command buffer and fence each frame. Right half alternates blue and white. |
| pair | Low | Two images, readbacks and fences. Submit both before either host fence wait. The ICD still serializes GPU work. Right halves must differ. |
| uniform | Medium | Vertex-stage buffer at set 0, binding 0 supplies yellow. Exercises a new descriptor path. |
| indexed | Medium | 16-bit indices skip green decoy geometry. New command stream segments must produce the red left half. |
| tiled | High | First optimal RGBA8 attachment and tiled readback. Expect the linear test pattern. |
| image-copy | High | Cube transfer path at 640×480 from optimal RGBA8 to linear RGBA8. Read the linear result into a buffer. |
| depth | High | Optimal color plus D32. Near red covers the left, then farther green covers the screen. Only the right becomes green. Mixing linear color and tiled depth is unsafe on NV50. |
| texture | High | Upload an optimal 2×2 texture, use a combined nearest sampler, check red/green/blue/white quadrants. |

The CPU reference checks every RGBA8 word including alpha, with no tolerance. It uses pixel masks independent of the geometry, command emission, shader assembly and memory layout. All dimensions are 256×256 except large and image-copy. The repeat test checks 20 warmup and 200 measured frames. A positive change in task resident bytes across the measured frames fails the test. RSS also reflects allocator and paging effects, so growth alone does not prove a leak. Stable RSS cannot rule out leaks within existing pages or in the kernel.

## Offline scope

```powershell
python -B features/check.py
```

The Mach-O compile uses the Darwin C header stand-ins in build-tools/standins and a temporary mach/mach.h for task_info types and declarations. The native CLI refusal test uses that declaration with failing task_info, an empty unistd.h and a refusing dlfcn.h. No stand-in is used on Misty. These tests exercise CLI dispatch, JSON failure reporting, shader regeneration and framing, symbol imports and independent pixel fixtures with deliberate corruption. They cannot validate SPIR-V execution, memory growth on macOS or hardware behavior.
