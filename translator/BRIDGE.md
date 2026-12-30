# How the Metal layer, translator and driver fit together

## Direct constant reads

The public push block is 128 bytes. After writing each draw's push and table
fields, the Metal layer passes their stage, location, physical address and
remaining length to the driver through `tvk_MetalDirectBindings1`.
`TVK_ADDRESS` fields use a guest bias of `0x80000000`. Stage constants, zero
storage and the table itself use physical addresses. The driver keeps the
original address texture and its submission references.

Pipeline creation keeps the ordinary vertex or fragment shader. It can also
compile a second version for literal word offsets after unrolling. Its slot
map follows any existing uniform buffers in c1 through c14. The driver aligns
each base down to 256 bytes and keeps the byte remainders in the private tail
of c0. It rebinds the slots and writes the remainders for every draw. c15 stays
reserved.

Unresolved indices, loads that aren't whole words and excess slots use the
ordinary lowering. A missing binding, mismatched field, unaligned address,
short range or a span past 64 KiB selects the original program for that stage.
`TVK_NO_FAST_CONSTANTS`, set at startup, turns the private call off.
`TVK_DEBUG_SHADER` reports the active slot counts.

## The translator

The bridge and its static library stay under the translator's dual licence.
Keep `LICENSE*` and the translator sources so it can be relinked. Use the
LGPL-3.0-or-later option to combine it with the separate MIT layer.
`crates/tvk-m2v/tvk_m2v.h` is ABI 1.

The profile turns on `shaderInt64`, `bufferDeviceAddress` and
`shaderSampledImageArrayDynamicIndexing` on Vulkan 1.2. The generic heap
reserves seven arrays. The C layout filters them by the SPIR-V binding and set
decorations actually emitted, to fit the 320M. Only sampled images and ordinary
floating-point samplers are accepted there. Compute may also write 2D float
pictures through storage images. Unhandled runtime dependencies,
specialisations and vertex pulling are refused. Dispatch uses direct full
groups. Like the rest of the driver, this assumes trusted local programs, valid
pointers and resources under the caller's control. The 16 MiB and 16384-function
caps and unwind guards don't protect against running out of memory or stack.

## Rebuilding

Run in `translator/`, with a nightly Rust toolchain that has the
`x86_64-apple-darwin` target.

```powershell
cargo test --offline -p tvk-m2v
cargo build --offline --release -p tvk-m2v --target x86_64-apple-darwin
Copy-Item target/x86_64-apple-darwin/release/libtvk_m2v.a .
```
