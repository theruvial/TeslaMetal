// Host-only declarations to compile the overrides. No SDK or kernel behavior
// is emulated. The tiny public bases deliberately have different slot counts.
using uint8_t = unsigned char;
using uint16_t = unsigned short;
using uint32_t = unsigned;
using uintptr_t = unsigned long;
using uint64_t = unsigned long long;
using UInt32 = unsigned;
using IOOptionBits = unsigned;
using SInt32 = int;
using int32_t = int;
using IOReturn = int;
using kern_return_t = int;
using task_t = struct task *;
extern task_t kernel_task;
class IOUserClient;
class OSSet;
struct kmod_info_t;
using kmod_start_func_t = int(kmod_info_t *, void *);
using kmod_stop_func_t = kmod_start_func_t;
#define KMOD_EXPLICIT_DECL(...)
#define APPLE_KEXT_OVERRIDE override
#define OSDeclareDefaultStructors(T) public: virtual ~T(); static const OSMetaClass *metaClass; private:
#define OSDefineMetaClassAndStructors(T, B) T::~T() {} static_assert(!__is_abstract(T), #T);
#define OSTypeID(T) T::metaClass
#define OSTypeAlloc(T) new T
#define OSDynamicCast(T, obj) static_cast<T *>(obj)

enum { KERN_SUCCESS, KERN_FAILURE, kIOReturnSuccess, kIOReturnBadArgument,
       kIOReturnUnsupported, kIOReturnNotPrivileged, kIODirectionInOut, kIOMemoryPhysicallyContiguous };
extern int version_major, version_minor, version_revision;
void bzero(void *, unsigned long);
void proc_selfname(char *, unsigned);
int proc_selfpid();
void IOLog(const char *, ...) __attribute__((format(printf,1,2)));
bool PE_parse_boot_argn(const char *, void *, int);
struct OSMetaClass { unsigned getClassSize() const; };
struct OSObject {
    static const OSMetaClass *metaClass;
    virtual ~OSObject();
    virtual void free();
    void retain();
    void release();
};
struct OSSymbol : OSObject {
    static const OSSymbol *withCString(const char *);
    void release() const;
};
struct IOSimpleLock;
IOSimpleLock *IOSimpleLockAlloc();
int IOSimpleLockLockDisableInterrupt(IOSimpleLock *);
void IOSimpleLockUnlockEnableInterrupt(IOSimpleLock *, int);
struct OSString : OSObject { static OSString *withCString(const char *); const char *getCStringNoCopy(); };
struct OSData : OSObject { static OSData *withBytes(const void *, unsigned); const void *getBytesNoCopy() const; unsigned getLength() const; };
struct OSBoolean : OSObject { bool isTrue() const; };
struct OSDictionary : OSObject {
    static OSDictionary *withCapacity(unsigned);
    OSObject *getObject(const char *) const;
    bool setObject(const char *, OSObject *);
};
extern OSBoolean *kOSBooleanTrue;
struct OSIterator : OSObject { OSObject *getNextObject(); };
struct IORegistryPlane;
extern const IORegistryPlane *gIOServicePlane, *gIODTPlane;
using size_t = decltype(sizeof 0);
using IORangeScalar = uint64_t;
using IODisplayModeID = int;
using IOIndex = int;
struct IOPixelInformation { unsigned bytesPerRow, activeWidth, activeHeight, bitsPerPixel; };
enum { kIOFBSystemAperture, kIOMapWriteCombineCache, kIOReturnNotReady, kIOReturnNoMemory,
       kIOReturnVMError, kIOReturnIOError, kIOReturnError, kIOReturnNotFound };
void IOSleep(unsigned);
using thread_call_t = struct thread_call *;
using thread_call_param_t = void *;
thread_call_t thread_call_allocate(void (*)(thread_call_param_t, thread_call_param_t), thread_call_param_t);
bool thread_call_enter(thread_call_t);
void task_reference(task_t);
void task_deallocate(task_t);
unsigned kauth_getuid();
extern const char *kIOClientPrivilegeAdministrator;
task_t current_task();
struct IORegistryEntry : OSObject {
    static IORegistryEntry *getRegistryRoot();
    static IORegistryEntry *fromPath(const char *, const IORegistryPlane *);
    OSObject *copyProperty(const char *);
    virtual IOReturn setProperties(OSObject *);
    bool setProperty(const char *, const char *);
    bool setProperty(const char *, bool);
    bool setProperty(const char *, uint64_t, unsigned);
    bool setProperty(const char *, const void *, unsigned);
    void removeProperty(const char *);
    bool setProperty(const char *, OSObject *);
    IORegistryEntry *getParentEntry(const IORegistryPlane *) const;
    const char *getName() const;
};
struct IOService : IORegistryEntry {
    virtual IOService *probe(IOService *, SInt32 *);
    virtual bool start(IOService *);
    virtual void stop(IOService *);
    virtual IOReturn message(UInt32, IOService *, void * = 0);
    virtual bool terminate(IOOptionBits = 0);
    virtual IOReturn newUserClient(task_t, void *, UInt32, IOUserClient **);
    virtual IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **); // not its real slot
    bool init(OSDictionary *);
    bool attach(IOService *);
    void detach(IOService *);
    void registerService();
    static OSDictionary *serviceMatching(const char *);
    static IOService *getResourceService();
    static OSIterator *getMatchingServices(OSDictionary *);
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *);
    IOService *getProvider() const;
};
// 34 methods of its own, so its subclasses start where the kit's table does (300).
class IOUserClient : public IOService {
public:
    static IOReturn clientHasPrivilege(void *, const char *);
    virtual void client0();
    virtual void client1();
    virtual void client2();
    virtual void client3();
    virtual void client4();
    virtual void client5();
    virtual void client6();
    virtual void client7();
    virtual void client8();
    virtual void client9();
    virtual void client10();
    virtual void client11();
    virtual void client12();
    virtual void client13();
    virtual void client14();
    virtual void client15();
    virtual void client16();
    virtual void client17();
    virtual void client18();
    virtual void client19();
    virtual void client20();
    virtual void client21();
    virtual void client22();
    virtual void client23();
    virtual void client24();
    virtual void client25();
    virtual void client26();
    virtual void client27();
    virtual void client28();
    virtual void client29();
    virtual void client30();
    virtual void client31();
    virtual void client32();
    virtual void client33();
};
enum { kIOPCIConfigBaseAddress0 = 0x10, kIOMapInhibitCache = 0x100, kIOMapReadOnly = 0x1000 };
struct IOMemoryMap;
using IOByteCount = unsigned long long;
enum { kSecondScale = 1000000000 };
void clock_interval_to_deadline(uint32_t, uint32_t, uint64_t *);
bool thread_call_enter_delayed(thread_call_t, uint64_t);
int proc_selfpid();
struct IOPCIDevice : IOService { IOMemoryMap *mapDeviceMemoryWithRegister(unsigned char, IOOptionBits); };
struct IORangeAllocator : OSObject {
    enum { kLocking = 1 };
    static IORangeAllocator *withRange(uint64_t, uint64_t, unsigned = 0, unsigned = 0);
    bool allocate(uint64_t, uint64_t *, uint64_t = 0);
    void deallocate(uint64_t, uint64_t);
    bool allocateRange(uint64_t, uint64_t);
};
struct IOBufferMemoryDescriptor : OSObject {
    static IOBufferMemoryDescriptor *inTaskWithOptions(task_t, unsigned, unsigned, unsigned);
    int prepare();
    int complete();
    void *getBytesNoCopy();
    uint64_t getPhysicalAddress();
};
struct IOMemoryMap : OSObject {
    uint64_t getVirtualAddress();
    uint64_t getLength();
    uint64_t getPhysicalSegment(IOByteCount, IOByteCount *, IOOptionBits = 0);
};
struct IODeviceMemory : OSObject { IOMemoryMap *map(IOOptionBits); };
struct IOMemoryDescriptor : OSObject {
    static IOMemoryDescriptor *withAddressRange(uint64_t, uint64_t, IOOptionBits, task_t);
    IOMemoryMap *map(IOOptionBits = 0);
    int prepare();
    int complete();
    uint64_t getLength();
    uint64_t readBytes(uint64_t, void *, uint64_t);
};
struct IOFramebuffer : IOService {
    IOReturn getCurrentDisplayMode(IODisplayModeID *, IOIndex *);
    IOReturn getPixelInformation(IODisplayModeID, IOIndex, int, IOPixelInformation *);
    IODeviceMemory *getApertureRange(int);
};

// Frame worker, clock and user copies, declarations only.
struct IOLock;
IOLock *IOLockAlloc();
void IOLockLock(IOLock *);
void IOLockUnlock(IOLock *);
using user_addr_t = uint64_t;
int copyin(user_addr_t, void *, size_t);
int copyout(const void *, user_addr_t, size_t);
void *IOMalloc(size_t);
void clock_get_uptime(uint64_t *);
void absolutetime_to_nanoseconds(uint64_t, uint64_t *);
enum { kIOReturnBusy = 100 };
struct OSNumber : OSObject { unsigned unsigned32BitValue() const; unsigned long long unsigned64BitValue() const; };
static inline unsigned min(unsigned a, unsigned b) { return a < b ? a : b; }
using int16_t = short;
void IOFree(void *, size_t);
void OSSynchronizeIO();
#define OSSafeReleaseNULL(p) do { if (p) (p)->release(); (p) = nullptr; } while (0)
void IODelay(unsigned);
enum { kIODirectionOut = 200, kIOReturnNoDevice, kIOReturnTimeout, kMicrosecondScale = 1000 };
// Direct.inc: its thread, and whether a process still runs.
int snprintf(char *, size_t, const char *, ...) __attribute__((format(printf,3,4)));
using thread_t = struct thread *;
using wait_result_t = int;
int kernel_thread_start(void (*)(void *, wait_result_t), void *, thread_t *);
void thread_deallocate(thread_t);
int thread_terminate(thread_t);
thread_t current_thread();
using proc_t = struct proc *;
proc_t proc_find(int);
int proc_rele(proc_t);
