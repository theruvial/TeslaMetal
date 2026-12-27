/* STAND-IN for Darwin <IOKit/IOKitLib.h>.
 * Types and return codes follow IOKit/IOTypes.h and IOKit/IOReturn.h;
 * only the functions the backend calls are declared. */
#ifndef _WB_IOKITLIB_H_
#define _WB_IOKITLIB_H_
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <CoreFoundation/CoreFoundation.h>
typedef int kern_return_t;
typedef unsigned int mach_port_t;
typedef mach_port_t io_object_t;
typedef io_object_t io_service_t;
typedef io_object_t io_iterator_t;
typedef io_object_t io_connect_t;
typedef io_object_t io_registry_entry_t;
typedef uint32_t IOOptionBits;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
typedef char io_name_t[128];
#define KERN_SUCCESS 0
/* IOReturn.h (iokit_common_msg codes) */
#define kIOReturnSuccess 0
#define kIOReturnError 0xe00002bc
#define kIOReturnNoMemory 0xe00002bd
#define kIOReturnNoResources 0xe00002be
#define kIOReturnIPCError 0xe00002bf
#define kIOReturnNoDevice 0xe00002c0
#define kIOReturnNotPrivileged 0xe00002c1
#define kIOReturnBadArgument 0xe00002c2
#define kIOReturnLockedRead 0xe00002c3
#define kIOReturnLockedWrite 0xe00002c4
#define kIOReturnExclusiveAccess 0xe00002c5
#define kIOReturnBadPath 0xe00002c6
#define kIOReturnUnsupported 0xe00002c7
#define kIOReturnBusy 0xe00002d5
#define kIOReturnTimeout 0xe00002d6
#define kIOReturnNotPermitted 0xe00002e2
#define kIOMapAnywhere 0x00000001
extern mach_port_t kIOMainPortDefault;
/* The real SDK exposes mach_task_self() as a macro over a global port;
 * declared as a function here, which the call sites accept identically. */
mach_port_t mach_task_self(void);
CFMutableDictionaryRef IOServiceMatching(const char *name);
kern_return_t IOServiceGetMatchingServices(mach_port_t mainPort, CFDictionaryRef matching, io_iterator_t *existing);
io_service_t IOServiceGetMatchingService(mach_port_t mainPort, CFDictionaryRef matching);
io_object_t IOIteratorNext(io_iterator_t iterator);
void IOIteratorReset(io_iterator_t iterator);
bool IOIteratorIsValid(io_iterator_t iterator);
kern_return_t IOObjectRelease(io_object_t object);
kern_return_t IOObjectRetain(io_object_t object);
kern_return_t IORegistryEntryGetRegistryEntryID(io_registry_entry_t entry, uint64_t *entryID);
CFTypeRef IORegistryEntryCreateCFProperty(io_registry_entry_t entry, CFStringRef key, CFAllocatorRef allocator, IOOptionBits options);
kern_return_t IOServiceOpen(io_service_t service, mach_port_t owningTask, uint32_t type, io_connect_t *connect);
kern_return_t IOServiceClose(io_connect_t connect);
kern_return_t IOConnectCallMethod(mach_port_t connection, uint32_t selector,
                                  const uint64_t *input, uint32_t inputCnt,
                                  const void *inputStruct, size_t inputStructCnt,
                                  uint64_t *output, uint32_t *outputCnt,
                                  void *outputStruct, size_t *outputStructCnt);
kern_return_t IOConnectMapMemory64(mach_port_t connect, uint32_t memoryType, mach_port_t task,
                                   mach_vm_address_t *atAddress, mach_vm_size_t *ofSize, IOOptionBits options);
kern_return_t IOConnectUnmapMemory64(mach_port_t connect, uint32_t memoryType, mach_port_t task, mach_vm_address_t address);
#endif
