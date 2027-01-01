/* Offline framework boundary. Values are test tokens, not SDK constants. */
typedef uint32_t io_service_t, io_iterator_t, io_connect_t;
typedef uint64_t mach_vm_address_t, mach_vm_size_t;
typedef int kern_return_t;
typedef const void *CFTypeRef;
typedef void *CFMutableDictionaryRef;
#define CFSTR(s) (s)
enum {
   KERN_SUCCESS, kIOReturnNoMemory, kIOReturnNoDevice, kIOReturnNotPermitted,
   kIOReturnBusy, kIOReturnTimeout, kIOReturnUnsupported, kIOMapAnywhere,
   kIOMainPortDefault, CLOCK_MONOTONIC, kIOReturnNotPrivileged
};
uint32_t mach_task_self(void);
int getpid(void);
uint64_t clock_gettime_nsec_np(int);
CFMutableDictionaryRef IOServiceMatching(const char *);
int IOServiceGetMatchingServices(uint32_t, CFMutableDictionaryRef, io_iterator_t *);
io_service_t IOIteratorNext(io_iterator_t);
int IOObjectRelease(uint32_t);
int IORegistryEntryGetRegistryEntryID(io_service_t, uint64_t *);
CFTypeRef IORegistryEntryCreateCFProperty(io_service_t, const char *, void *, uint32_t);
unsigned CFGetTypeID(CFTypeRef);
unsigned CFDataGetTypeID(void);
long CFDataGetLength(CFTypeRef);
const uint8_t *CFDataGetBytePtr(CFTypeRef);
void CFRelease(CFTypeRef);
int IOServiceOpen(io_service_t, uint32_t, uint32_t, io_connect_t *);
int IOServiceClose(io_connect_t);
int IOConnectCallMethod(io_connect_t, uint32_t, const uint64_t *, uint32_t, const void *, size_t,
                        uint64_t *, uint32_t *, void *, size_t *);
int IOConnectMapMemory64(io_connect_t, uint32_t, uint32_t, mach_vm_address_t *, mach_vm_size_t *, uint32_t);
int IOConnectUnmapMemory64(io_connect_t, uint32_t, uint32_t, mach_vm_address_t);
