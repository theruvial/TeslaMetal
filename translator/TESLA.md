# metal2vulkan-tesla — Tesla fixed-bindings mode

This tree is a copy of upstream **steelbrain/metal2vulkan**, Cargo version
**0.2.0**, taken from the vendored snapshot at detached HEAD
**`2b35d6f6d76014799c52ef7714cfcccf3eca9bf5`** (2026-12-23; a development
commit past the `v0.2.0` tag), copied 2026-12-24 for the MacBook71-VulkanDriver
project. Upstream's licence files (`LICENSE`, `LICENSE-GPL-2.0`,
`LICENSE-GPL-3.0`, `LICENSE-LGPL-3.0`) and every file header are preserved
exactly; the copy is dual-licensed **GPL-2.0-or-later OR LGPL-3.0-or-later**
at the recipient's choice, as upstream's `LICENSE` states. This file is the
only addition at the tree root; upstream files were edited only where the
mode requires it, and each such edit is commented `Tesla fixed-bindings mode`
at the site.

## The mode

Upstream binds every texture and sampler through set 1's heap arrays:
unsized `OpTypeRuntimeArray` variables (one per class) at fixed bindings,
indexed non-uniformly by resource-ID handle. That needs
`runtimeDescriptorArray`, `descriptorBindingPartiallyBound`,
update-after-bind bindings and the non-uniform indexing features. The
GeForce 320M under tesla-vulkan offers none of them; it offers the Vulkan
1.0 dynamic-indexing features and at most **16 textures and 16 samplers per
stage**.

`--tesla-fixed-bindings` (CLI) / `Device::with_tesla_fixed_bindings(true)`
(library) selects the mode, recorded in `ProfileFields::tesla_fixed_bindings`
and so in the profile fingerprint — the two modes never share an artifact.
In the mode:

- Each set-1 heap array is declared as a **fixed array** instead of an
  unsized runtime array: **15 elements for every texture class**
  (`TESLA_FIXED_TEXTURES`) and **16 for each sampler array**
  (`TESLA_FIXED_BINDINGS`). The pipeline layout's set-1 bindings keep
  their numbers (0 sampled images, 1 storage images, 2–4 samplers by use,
  5/6 texel buffers) with **those counts and no binding flags**, and the
  set is not an update-after-bind pool.
- The texture count is 15, not 16: the 320M has 16 texture units per
  stage, and in tesla-vulkan a stage that reads the buffer-address
  (physical-address) table spends one of them on the driver's
  global-memory texture — the driver assigns buffer addresses a slot
  from the same texture-unit pool in graphics stages (`tvk_build_slots`
  in tesla-vulkan's `tvk_shader.c`). Samplers draw on the separate TSC
  pool, which that slot does not touch, so the sampler count stays 16.
- Heap accesses are emitted as plain access chains (the elements are
  treated as dynamically uniform), so a module needs only the array kinds'
  dynamic-indexing capabilities, never `ShaderNonUniform` or a
  non-uniform indexing feature.
- Selection refuses a stage that uses **more than 15 texture slots or
  more than 16 sampler slots**, with an error naming the count it needs
  (`MaxPerStageDescriptorSampledImages` / `MaxPerStageDescriptorSamplers`,
  required vs 15 / 16). Nothing is silently truncated or wrapped.
  Textures and samplers reached through a heap group (an argument
  buffer's members) have no slot count; the fixed array length itself is
  their bound, and the consumer must assign resource IDs below 15 for
  textures and below 16 for samplers, as the 320M's 16-texture-unit
  model requires.

Not covered by the mode, by design: the second-plane (YCbCr) set-2 array
keeps its upstream runtime-array form, and the tile-blur and
fragment-store refusals are upstream's own and unchanged.

## Licence election

This copy is used under upstream's dual grant; no code from any other fork is in
this tree.
