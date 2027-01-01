/*
 * Keep Mach ports, registry lifetimes and the externalMethod envelope out of
 * the request builders. Offline tests replace the framework at this boundary.
 * SPDX-License-Identifier: MIT
 */
#include "tvk_iokit.h"

#ifdef TVK_FAKE_IOKIT
#include "fake_sdk.h"
#else
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <time.h>
#include <unistd.h>
#endif

static int
io_error(kern_return_t kr)
{
   switch (kr) {
   case KERN_SUCCESS: return 0;
   case kIOReturnNoMemory: return -ENOMEM;
   case kIOReturnNoDevice: return -ENODEV;
   case kIOReturnNotPrivileged:
   case kIOReturnNotPermitted: return -EACCES;
   case kIOReturnBusy: return -EBUSY;
   case kIOReturnTimeout: return -ETIMEDOUT;
   case kIOReturnUnsupported: return -ENOTSUP;
   default: return -EIO;
   }
}

static int
identify(io_service_t service, struct tvk_candidate *c)
{
   uint64_t id;
   if (IORegistryEntryGetRegistryEntryID(service, &id) != KERN_SUCCESS)
      return -ENODEV;

   CFTypeRef data = IORegistryEntryCreateCFProperty(service, CFSTR("TVKPCI"), NULL, 0);
   if (!data)
      return -ENODEV;
   int ret = -EPROTO;
   if (CFGetTypeID(data) == CFDataGetTypeID() && CFDataGetLength(data) == 9) {
      const uint8_t *p = CFDataGetBytePtr(data);
      c->service = service;
      c->vendor = p[0] | p[1] << 8;
      c->info.pci_device = p[2] | p[3] << 8;
      c->info.pci_domain = p[4] | p[5] << 8;
      c->info.pci_bus = p[6];
      c->info.pci_dev = p[7];
      c->info.pci_func = p[8];
      if (p[7] < 32 && p[8] < 8 &&
          snprintf(c->info.path, sizeof(c->info.path), "tvk:%016llx", (unsigned long long)id) == 20)
         ret = 0;
   }
   CFRelease(data);
   return ret;
}

int
tvk_platform_enumerate(int (*found)(const void *, void *), void *ctx)
{
   if (!found)
      return -EINVAL;
   CFMutableDictionaryRef match = IOServiceMatching("TVKGPU");
   if (!match)
      return -ENOMEM;
   io_iterator_t it;
   int ret = io_error(IOServiceGetMatchingServices(kIOMainPortDefault, match, &it));
   if (ret)
      return ret;

   io_service_t service;
   while ((service = IOIteratorNext(it))) {
      struct tvk_candidate c = {0};
      ret = identify(service, &c);
      if (!ret)
         ret = found(&c, ctx);
      IOObjectRelease(service);
      if (ret)
         break;
   }
   IOObjectRelease(it);
   return ret;
}

/* Monterey hands every refused IOServiceOpen over as "unsupported", whatever
 * the kext returned (seen 2027-01-01), so the retry below never ran. The kext
 * therefore names the process it last turned away only for a taken place. */
static int
only_busy(io_service_t service)
{
   int mine = 0;
   CFTypeRef data = IORegistryEntryCreateCFProperty(service, CFSTR("TVKBusyFor"), NULL, 0);
   if (!data)
      return 0;
   if (CFGetTypeID(data) == CFDataGetTypeID() && CFDataGetLength(data) == 4) {
      int32_t pid;
      memcpy(&pid, CFDataGetBytePtr(data), sizeof(pid));
      mine = pid == getpid();
   }
   CFRelease(data);
   return mine;
}

/* One app at a time has the chip beside the desktop. The place of one that
 * just ended frees within milliseconds, and our own probe closes right
 * before the real open. A refusal is final and is not asked again. */
enum { OPEN_TRIES = 20, OPEN_NAP_NS = 50000000 };
static void
nap(void)
{
#ifndef TVK_FAKE_IOKIT
   nanosleep(&(struct timespec){ .tv_nsec = OPEN_NAP_NS }, NULL);
#endif
}

int
tvk_io_open(uint32_t service, tvk_dev_t *dev)
{
   io_connect_t port;
   unsigned type = 0;
#ifndef TVK_FAKE_IOKIT
   /* Explicit opt-in only. A 1.0.0 service refuses the new open type. */
   const char *direct = getenv("TVK_DIRECT");
   if (direct && !strcmp(direct, "1")) type = 1;
#endif
   int ret;
   for (unsigned i = 1;; i++) {
      ret = io_error(IOServiceOpen(service, mach_task_self(), type, &port));
      if (ret == -ENOTSUP && only_busy(service))
         ret = -EBUSY;
      if (ret != -EBUSY || i >= OPEN_TRIES)
         break;
      nap();
   }
   if (!ret)
      *dev = port;
   return ret;
}

void
tvk_platform_close(tvk_dev_t dev)
{
   if (dev > 0 && dev < UINT32_MAX) {
      int ret = io_error(IOServiceClose((io_connect_t)dev));
      if (ret)
         fprintf(stderr, "tesla: IOServiceClose failed (%d)\n", ret);
   }
}

int
tvk_io_call(tvk_dev_t dev, const struct tvk_hdr *req, void *reply, size_t size, uint64_t *status)
{
   uint32_t count = 1;
   size_t actual = size;
   int ret = io_error(IOConnectCallMethod((io_connect_t)dev, 0, NULL, 0, req, req->size,
                                          status, &count, reply, &actual));
   if (ret)
      return ret;
   return count == 1 && actual == size ? 0 : -EPROTO;
}

int
tvk_io_map(tvk_dev_t dev, uint32_t type, uint64_t *address, uint64_t *size)
{
#if !defined(TVK_FAKE_IOKIT) || defined(TVK_SHADOW_SELECTORS)
   uint64_t key = type, out[2] = {0};
   uint32_t count = 2;
   int ret = io_error(IOConnectCallMethod((io_connect_t)dev, 1, &key, 1, NULL, 0,
                                          out, &count, NULL, NULL));
   if (ret) return ret;
   if (count != 2) return -EPROTO;
   *address = out[0];
   *size = out[1];
   return 0;
#else
   mach_vm_address_t addr = 0;
   mach_vm_size_t length = 0;
   int ret = io_error(IOConnectMapMemory64((io_connect_t)dev, type, mach_task_self(),
                                            &addr, &length, kIOMapAnywhere));
   if (!ret) {
      *address = addr;
      *size = length;
   }
   return ret;
#endif
}

int
tvk_io_unmap(tvk_dev_t dev, uint32_t type, uint64_t address)
{
#if !defined(TVK_FAKE_IOKIT) || defined(TVK_SHADOW_SELECTORS)
   (void)address;
   uint64_t key = type;
   return io_error(IOConnectCallMethod((io_connect_t)dev, 2, &key, 1, NULL, 0,
                                       NULL, NULL, NULL, NULL));
#else
   return io_error(IOConnectUnmapMemory64((io_connect_t)dev, type, mach_task_self(), address));
#endif
}

uint64_t
tvk_io_now(void)
{
   return clock_gettime_nsec_np(CLOCK_MONOTONIC);
}
