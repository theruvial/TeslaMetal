"""Run acquire, present and padded conversion on the host without an SDK."""
from pathlib import Path
import os, subprocess, tempfile

here = Path(__file__).resolve().parent
tools = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
source = (here/"tvk_wsi.c").read_text()
with tempfile.TemporaryDirectory(dir=here) as folder:
    path = Path(folder)
    physical = (here/"tvk_physical_device.c").read_text(encoding="utf8")
    device = (here/"tvk_device.c").read_text(encoding="utf8")
    image = (here/"tvk_image.c").read_text(encoding="utf8")
    (path/"heaps.inc").write_text(physical[physical.index("   if (pdev->vram_size) {"):physical.index("   pdev->sync_types[0]")])
    (path/"choose.inc").write_text(source[source.index("static unsigned\npresentation_type"):source.index("static VkResult\nallocate_slot")] +
                                  device[device.index("uint32_t\ntvk_memory_type_bits"):device.index("/* Una memoria")] +
                                  image[image.index("static uint32_t\nimage_type_bits"):image.index("static void\ntvk_image_memory_requirements")])
    (path/"slots.inc").write_text(source[source.index("struct VkSurfaceKHR_T"):source.index("static VkResult")])
    (path/"present.inc").write_text(source[source.index("VkResult\ntvk_GetPhysicalDeviceSurfaceCapabilitiesKHR"):source.index("void\ntvk_DestroySwapchainKHR")] + source[source.index("VkResult\ntvk_GetSwapchainImagesKHR"):])
    (path/"alloc.inc").write_text(source[source.index("void\ntvk_DestroySwapchainKHR"):source.index("/* Prefer coherent cached RAM")] +
                                 source[source.index("static VkResult\nallocate_slot"):source.index("VkResult\ntvk_GetSwapchainImagesKHR")])
    subprocess.run([tools/"clang.exe", "-std=c11", "-I", path, "-I", here,
                    "-I", here.parent/"mesa/include", here/"checks/wsi.c", "-o", "check.exe"],
                   cwd=folder, check=True, env=dict(os.environ,TMP=folder,TEMP=folder))
    subprocess.run([path/"check.exe"], check=True, cwd=folder)
print("Padded RGBA, sync consumption, resize and close checks passed.")
