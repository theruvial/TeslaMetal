# Credits and licences

TeslaMetal stands on other people's work. Each part keeps its own licence, and the notices in the individual files always apply.

| Part | Where | From | Licence |
|---|---|---|---|
| Tesla Vulkan driver | `vulkan/driver/`, `vulkan/generated/tesla/` | [tesla-vulkan](https://github.com/jlcampana/tesla-vulkan) v0.1.0 by Jose Luis Campaña Perez, ported to macOS and changed | MIT (`vulkan/driver/LICENSE`) |
| Shader compiler and Vulkan runtime | `vulkan/mesa/`, `vulkan/generated/` | A subset of [Mesa](https://gitlab.freedesktop.org/mesa/mesa), commit `f4a7eabe72a5a70ae38f9f9ffd35259f562b7c7b` | Mostly MIT. Exceptions are marked per file, with texts in `vulkan/mesa/licenses/` |
| Chip programming: registers, memory tables, context program | `vulkan/hw/`, `vulkan/kext/`, `vulkan/raw/`, `vulkan/fake/`, `vulkan/review/` | Adapted from [nouveau](https://nouveau.freedesktop.org/) in Linux 6.12. Authors include Ben Skeggs, Marcin Kościelnicki, Martin Peres and Red Hat | MIT. Full notices in the `NOTICE` files next to the code |
| Metal shader translator | `translator/` | [metal2vulkan](https://github.com/steelbrain/metal2vulkan) 0.2.0, commit `2b35d6f6d76014799c52ef7714cfcccf3eca9bf5`, plus our profile for this chip and the `tvk-m2v` C interface | GPL-2.0-or-later OR LGPL-3.0-or-later (`translator/LICENSE`), our changes included |
| Accelerator add-on and screen driver | `accel-driver/` | Adapted from [NullMoth's macOS NVIDIA driver](https://github.com/nullmoth/nvidia-macos-driver), Copyright (c) 2026 NullMoth Systems, commit `9b26f2568be635f99f492371d9d409112d43a1a7`, plus our changes | GPL-3.0-only (`accel-driver/LICENSE`) |
| Everything else | `metal/`, `tests/`, `check/`, `vulkan/core/`, `vulkan/backend/`, `vulkan/live/` and so on | TeslaMetal | MIT (`LICENSE`) |

The clock decoder in `vulkan/raw/clocks.h` is adapted from Linux 6.12 nouveau's `nvkm/subdev/clk/gt215.c` by Ben Skeggs and Roy Spliet. The file includes the Red Hat copyright and MIT notice.

The video engine code in `vulkan/hw/video.c` is adapted from Linux 6.12 nouveau (`falcon.c`, `g98.c`, `gt215.c`, MIT, notices in `vulkan/hw/video.NOTICE`). `vulkan/video/vp4.c` is ported from Mesa's nouveau video code by Maarten Lankhorst (MIT, notice in the file). `vulkan/video/fetch-video-firmware.py` runs [envytools](https://github.com/envytools/firmware)' `extract_firmware.py`, which it downloads. NVIDIA's firmware is not part of this repo.

The wake code in `vulkan/kext/Post.h`, `Relight.h` and `Wake.h` follows Linux 6.12 nouveau's `bios/init.c` and its display code (MIT, copyright Red Hat Inc.; the same permission notice as in `vulkan/hw/video.NOTICE`). The video BIOS scripts are read from the Mac's own chip at run time. None of the BIOS is in this repo.

The translator is built into its own library, `libtvk_m2v.dylib`, and the MIT Metal layer calls it through a small C interface. We use it under the LGPL-3.0-or-later option. If you pass on binaries, follow that licence too: include its text and the translator's source, and let people replace the library.

`check/sdk/` and `vulkan/build-tools/standins/` hold small stand-in headers written for syntax checks on a PC. They are not Apple's SDK.

Not affiliated with NVIDIA or Apple. Their names are used only to say what the hardware and interfaces are.

The media-process sharing, video start-up scripts in `vulkan/install/` and the `vulkan/video/` decoder glue are TeslaMetal's own work (MIT, `LICENSE`). The decoder core `vulkan/video/vp4.c` keeps Maarten Lankhorst's Mesa MIT notice in the file; `decode.c`/`h264.c` are MIT with SPDX headers. NVIDIA firmware is fetched by the user and is never in this repo.
