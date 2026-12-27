/* Inspect both live and unimplemented slots after dyld binds the ICD. */
#include "tvk_entrypoints.h"
__attribute__((visibility("default"))) int tvk_missing_slot_is_null(void)
{
    return tvk_device_entrypoints.AcquireNextImageKHR != NULL &&
           tvk_device_entrypoints.QueuePresentKHR != NULL &&
           tvk_device_entrypoints.CreateSwapchainKHR != NULL &&
           tvk_instance_entrypoints.CreateMacOSSurfaceMVK != NULL &&
           tvk_instance_entrypoints.CreateMetalSurfaceEXT != NULL &&
           tvk_device_entrypoints.CreateSharedSwapchainsKHR == NULL;
}
