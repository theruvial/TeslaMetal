// TVKGPU for the measured MCP89. One sleepable lock protects core, mappings,
// chip access and the completion timer. Only the opt-in thermal monitor
// uses a separate lock and loop, independent of submission and retirement.
#ifdef TVK_OFFLINE
#include "standins.h"
#else
#include <sys/proc.h>
#include <libkern/c++/OSSymbol.h>
#include <IOKit/IOService.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODMACommand.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <sys/kauth.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <kern/task.h>
#include <kern/sched_prim.h>
extern "C" {
extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);
KMOD_EXPLICIT_DECL(org.thea.TVKGPU, "1.3.63", _start, _stop);
__private_extern__ kmod_start_func_t *_realmain = nullptr;
__private_extern__ kmod_stop_func_t *_antimain = nullptr;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
}
#endif
#include "tvk_hw.h"
#include "Wake.h"
#include "Relight.h"
#include "Replay.h"
#include "display.h"
#include "ConsoleProof.h"
#include "video.h"

static int arg(const char *key) {
    int v = 0;
    return PE_parse_boot_argn(key, &v, sizeof v) ? v : 0;
}
static void logArena(void *, uint64_t size, uint32_t kind, uint32_t va,
                     uint32_t freePages, uint32_t longest) {
    IOLog("TVKGPU: arena %s size=%llu kind=0x%x va=0x%x free_pages=%u longest_run=%u\n",
          va ? "scattered" : "refused", size, kind, va, freePages, longest);
}
static int bootLevel() {
    int v = arg("tvkgpu");
    return (v >= 1 && v <= 3 && !arg("tvkoff") && !arg("tvkstep") &&
            !arg("tvkinv") && !arg("tvks1a")) ? v : 0;
}
static uint64_t clockNS(void *) {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}
// How often a running batch is looked at. There is no completion interrupt: at 1 ms every batch was noticed up to
// 1 ms late, and WindowServer waits for each of the four batches of a picture in turn (2026-12-30).
enum { TICK_US = 100 };
// IODelay keeps the processor busy, which is heat for nothing when the chip has a video picture to finish first. Every
// caller may sleep: the same waits go on in whole milliseconds. Few microseconds are not worth a switch (2027-01-02).
enum { NAP_US = 100 };
static void pauseUS(void *, uint32_t us) {
    if (us >= 1000) IOSleep(us / 1000);
    us %= 1000;
    int here;
    if (us >= NAP_US && assert_wait_timeout(&here, THREAD_UNINT, us, NSEC_PER_USEC) == THREAD_WAITING)
        thread_block(THREAD_CONTINUE_NULL);
    else if (us) IODelay(us);
}
static IOMemoryMap *mapping(IODeviceMemory *range, bool writable, uint64_t bytes, bool combine = false) {
    if (!range || range->getLength() < bytes) return nullptr;
    auto m = range->map(kIOMapUnique | (combine ? kIOMapWriteCombineCache : kIOMapInhibitCache) |
                        (writable ? 0 : kIOMapReadOnly));
    if (m && (!m->getVirtualAddress() || m->getLength() < bytes)) {
        m->release();
        return nullptr;
    }
    return m;
}
static IOMemoryMap *physical(uint32_t offset, uint32_t length, bool writable, bool combine = false) {
    auto range = IODeviceMemory::withRange(GPU_PHYS + offset, length);
    auto m = mapping(range, writable, length, combine);
    if (!m && combine) m = mapping(range, writable, length);
    if (range) range->release();
    return m;
}
static volatile uint32_t *words(IOMemoryMap *m) {
    return reinterpret_cast<volatile uint32_t *>(m->getVirtualAddress());
}
struct Apertures {
    IOMemoryMap *bar = nullptr, *front = nullptr, *arena = nullptr;
    uint32_t level, arenaEnd;
};
static uint32_t readReg(void *c, uint32_t a) {
    auto m = static_cast<Apertures *>(c);
    if ((a & 3) || a >= 0x1000000 || !m->bar) return ~0u;
    return words(m->bar)[a / 4];
}
static void writeReg(void *c, uint32_t a, uint32_t v) {
    auto m = static_cast<Apertures *>(c);
    if ((a & 3) || a >= 0x1000000 || !m->bar || m->level < 2) return;
    // Arena stores may still sit in a write-combining buffer. A register can start the chip, so they go first.
    __sync_synchronize();
#ifdef TVK_OFFLINE
    if (a >= 0x20000 && a < 0x21000) {
        if (a != 0x20064) __builtin_trap();
        ++thermalWrites;
    }
#endif
    words(m->bar)[a / 4] = v;
    __sync_synchronize();
}
static uint32_t readMem(void *c, uint32_t a) {
    auto m = static_cast<Apertures *>(c);
    if (a & 3) return ~0u;
    if (a < 0x650000 && m->front) return words(m->front)[a / 4];
    if (a >= GPU_BASE && a < m->arenaEnd && m->arena) return words(m->arena)[(a - GPU_BASE) / 4];
    return ~0u;
}
static void writeMem(void *c, uint32_t a, uint32_t v) {
    auto m = static_cast<Apertures *>(c);
    if (!(a & 3) && a >= GPU_BASE && a < m->arenaEnd && m->arena && m->level >= 2)
        words(m->arena)[(a - GPU_BASE) / 4] = v;
}
static void clearMem(void *c, uint32_t a, uint32_t n) {
    auto m = static_cast<Apertures *>(c);
    if (((a | n) & 3) || a < GPU_BASE || a >= m->arenaEnd || n > m->arenaEnd - a ||
        m->level < 2 || !m->arena) return;
    auto p = words(m->arena) + (a - GPU_BASE) / 4;
    for (uint32_t i = 0; i < n / 4; i++) p[i] = 0;
    __sync_synchronize();
}
// One descriptor backs both the cached user alias and the live DMA mapping.
// No pageable option. setMemoryDescriptor prepares the command until detach.
// For an import the descriptor covers the caller's own pages; `prepared` says
// they are wired and must be completed only after the command has let go.
struct Wired : gpu_system {
    IOMemoryDescriptor *buffer;
    IODMACommand *command;
    bool attached, prepared;
};
// Set when a buffer had to be kept because the bus would not let go of it. The
// core no longer counts that buffer, so nothing more is wired until a reboot.
static bool wiredLost;
// Refusals are caused by callers: 32 lines a boot, then silence.
static uint32_t wireLines;
#define WIRELOG(...) do { if (wireLines < 32) { ++wireLines; IOLog(__VA_ARGS__); } } while (0)
static int unwire(gpu_system *entry) {
    auto w = static_cast<Wired *>(entry);
    if (w->attached && w->command->clearMemoryDescriptor() != kIOReturnSuccess) {
        wiredLost = true;
        IOLog("TVKGPU: DMA detach failed, retaining buffer until reboot\n");
        return -1;
    }
    if (w->prepared && w->buffer->complete(kIODirectionInOut) != kIOReturnSuccess) {
        wiredLost = true;
        IOLog("TVKGPU: unwiring failed, retaining buffer until reboot\n");
        return -1;
    }
    if (w->command) w->command->release();
    if (w->buffer) w->buffer->release();
    IOFree(w, sizeof(Wired) + w->size / TVK_PAGE_SIZE * sizeof(uint64_t));
    return 0;
}
// The CPU copy behind a relocation (round 9, piece 2): one page between the
// arena aperture and a wired buffer, scalar 64-bit like transfer(). Tiling
// lives in the page-table kind, not in the bytes, so a verbatim copy
// preserves a tiled picture exactly.
static int moveCopy(void *ctx, uint32_t stolen, gpu_system *entry, uint32_t off, int toSystem) {
    auto m = static_cast<Apertures *>(ctx);
    auto w = static_cast<Wired *>(entry);
    // wire() only ever creates IOBufferMemoryDescriptors; Wired just
    // stores the base class.
    auto *buffer = static_cast<IOBufferMemoryDescriptor *>(w->buffer);
    if (!m->arena || !buffer || !buffer->getBytesNoCopy() ||
        stolen < GPU_USER || stolen >= m->arenaEnd || TVK_PAGE_SIZE > m->arenaEnd - stolen ||
        off > entry->size || TVK_PAGE_SIZE > entry->size - off)
        return -1;
    auto raw = reinterpret_cast<volatile uint64_t *>(words(m->arena) + (stolen - GPU_BASE) / 4);
    auto sys = static_cast<uint64_t *>(buffer->getBytesNoCopy()) + off / 8;
    __sync_synchronize(); // no arena read ahead of the register reads that found the chip idle
    if (toSystem)
        for (uint32_t i = 0; i < TVK_PAGE_SIZE / 8; i++) sys[i] = raw[i];
    else
        for (uint32_t i = 0; i < TVK_PAGE_SIZE / 8; i++) raw[i] = sys[i];
    __sync_synchronize();
    return 0;
}
#include "TVKPresent.h"
// Retained only after a real pipe transaction. Under the device lock.
struct Picture {
    IOMemoryDescriptor *identity;
    IOMemoryMap *host;
    uint32_t surface, stride, resets;
    uint64_t write, before;
    tvk_show_req request;
    enum State { Empty, Pending, Published, Poisoned } state;
};

#include "Console.inc"

// TVKAccel leaves its choice for this boot in the registry root: 2 is the direct start. No answer is a no.
static bool directStart() {
    auto root = IORegistryEntry::getRegistryRoot();
    auto value = root ? root->copyProperty("TVKBootWay") : nullptr;
    auto number = OSDynamicCast(OSNumber, value);
    const bool direct = number && number->unsigned32BitValue() == 2;
    if (value) value->release();
    return direct;
}

class TVKGPUClient;
// A retained service owns the quarantine for the rest of this boot.
// Never start another allocator over pages that might still have aliases.
static class TVKGPU *arenaOwner;
struct Shadow {
    Shadow *next;
    uint32_t client, type;
    tvk_mapping grant;
    IOBufferMemoryDescriptor *buffer;
    IOMemoryMap *map;
    uint32_t *before;
    bool direct, merge;
};

class TVKGPU : public IOService, public Apertures {
    OSDeclareDefaultStructors(TVKGPU)
    friend class TVKGPUClient;
    IOLock *lock = nullptr;
    IOPCIDevice *pci = nullptr;
    IODeviceMemory *barRange = nullptr;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *timer = nullptr;
    IOLock *heatLock = nullptr;
    IOWorkLoop *heatLoop = nullptr;
    IOTimerEventSource *heatTimer = nullptr;
    bool heatAttached = false, fullActive = false, tripped = false;
    bool heatParked = false;
    bool always = false;  // tvkfull=3
    bool hot = false;     // put back for plain heat, with everything else in order
    uint32_t calm = 0;    // looks in a row that were cool enough
    uint32_t seconds = 0; // left before the slowdown comes back by itself
    uint32_t idle = 0;    // tvkidle: the divider field after IDLE_NS without work, 0 = never slowed
    bool slowed = false;  // the chip is slow because it was idle, not because of heat
    uint64_t lastWork = 0;
    void working();
    static void monitor(OSObject *, IOTimerEventSource *);
    bool divider(uint32_t);
    bool cool(uint32_t);
    int stepFull(uint32_t);
    void keepLifted();
    uint64_t nextLook = 0;
    void restoreFull();
    void suspendFull();
    void wakeFull();
    int controlFull(unsigned, tvk_full_reply *);
    IONotifier *power = nullptr, *displayMatch = nullptr, *displayPower = nullptr;
    bool sleeping = false, parked = false, dark = false;
    // Set by safe(): no memory for its copy of the arena, so nothing was judged.
    bool starved = false;
    // powered: macOS tells us the real power change. going: it has announced a sleep and not yet said that it is awake again.
    bool powered = false, going = false;
    // Apart from powered: PMinit and the join are undone also when the driver's entry was refused (review 2027-01-01).
    bool pmStarted = false;
    TVKWake wakeState;
    TVKRelight relight;
    uint32_t *biosImage = nullptr; // the chip's video BIOS copy, for the panel's scripts
    unsigned biosSize = 0;
    // The video engines' firmware, kept while they are on: parking the chip switches them off, and nobody loads
    // them again (2027-01-01: no video after a sleep until the loader was run by hand).
    enum : unsigned { VideoFirst = 66048, VideoSecond = 50688, VideoThird = 16128, VideoBytes = VideoFirst + VideoSecond + VideoThird };
    uint32_t *videoImages = nullptr;
    int startVideo(const uint32_t *);
    void keepVideo(uint32_t *);
    void reloadVideo();
    bool wakeSwitch = false, cold = false; // tvkwake=1 (Wake.h); cold from the restore until the chip is up again
    void sleepNow();
    void relightPanel();
    bool woke = false;    // a cold chip was restored since the start: there is something to replay
    uint32_t replays = 0;
    IOReturn replay(uint64_t);
    IOReturn setProperties(OSObject *) override;
    uint64_t resumeRef = 0;
    uint32_t deferredClose = 0, deferredGuest[GPU_OWNERS] = {}; // the desktop is no guest, its entry stays empty
    size_t imageBytes = GPU_FULL_PT+0x4000;
    unsigned queued[2] = {}, streak = 0;
    // tvkhold=1..8 (ms), off by default. quiet: when the desktop's last batch ended.
    uint64_t grace = 0, longest = 0, quiet = 0, held = 0, forced = 0, away = 0; // away: all the time apps waited
    bool holds(uint32_t client, uint64_t asked) {
        const auto &desk = g->share.owner[GPU_DESKTOP]; // its job may run while a player has the turn
        const bool busy = __atomic_load_n(&queued[GPU_DESKTOP],__ATOMIC_SEQ_CST) || (g->pending && !gpu_app(g)) ||
                          (desk.live && desk.pending);
        // An app that has the turn only makes way for a desktop batch already waiting.
        return gpu_hold_app(mach_absolute_time(),asked,client==g->s.active ? 0 : quiet,busy,grace,longest);
    }
    // Under the device lock, which the sleep gives up. A signal must not end it.
    bool makeWay(const uint32_t &client) {
        const uint64_t asked=mach_absolute_time();
        bool waited=false;
        while (online && client && holds(client,asked)) {
            uint64_t delta;
            nanoseconds_to_absolutetime(500000,&delta);
            waited=true;
            IOLockSleepDeadline(lock,g,mach_absolute_time()+delta,THREAD_UNINT);
        }
        if (waited) {
            ++held;
            away+=mach_absolute_time()-asked;
            if (mach_absolute_time()-asked>=longest) ++forced;
        }
        return waited;
    }
    bool choose(uint32_t client) {
        if (!g->share.mode || client==g->s.active) return true;
        if (!g->share.side) finish(true);
        else {
            // The turn goes to a channel that is on the chip: nobody has to end. Otherwise whoever must leave it ends
            // here, where its shadow copies are merged, and not in gpu_select. The player's video stays, unless the next
            // one brings a video channel of its own.
            unsigned to=GPU_DESKTOP;
            while (to<GPU_PLAYER && g->share.owner[to].id!=client) ++to;
            const auto &next=g->share.owner[to];
            const unsigned other=gpu_beside(g);
            const bool video=next.ref && next.count && gpu_video_unit(next.objects[0].oclass)>=0;
            if (!next.live) {
                if (to==GPU_PLAYER || video || g->chid!=2) finish(true);
                if (video || (other<GPU_OWNERS && g->share.owner[other].chid!=2)) finishBeside(true);
            }
        }
        const bool chosen = !gpu_select(g,client);
        keepLost();
        return chosen;
    }
    uint32_t *vmImage = nullptr;
    static bool foundDisplay(void *, void *, IOService *, IONotifier *);
    static IOReturn displayInterest(void *, void *, UInt32, IOService *, void *, vm_size_t);
    bool checkVM(bool);
    void park();
    void resume();
    bool available();
    bool pressure = false;
    gpu *g = nullptr;
    Shadow *shadows = nullptr;
    bool opened = false, online = false, observed = false, proof = false, armed = false, pinned = false;
    bool allowConsole = false, allowDirect = false, allowDesktop = false, exposed = false;
    Picture pictures[16] = {};
    uint64_t latest = 0;
    unsigned replace = 0;
    bool enabled = false;
    int publish(uint32_t, const tvk_show_req &);
    IOReturn present(TVKPresent &);
    int settle(Picture &, bool discard = false);
    int settleAll(uint32_t handle = 0);
    void releasePictures();
    bool desktopImport = false; // tvkimport=2: WindowServer may import too
    // Set only while a privileged import request of this very task is handled.
    task_t importTask = nullptr;
    bool identity();
    bool alone();
    static int safe(void *);
    static gpu_system *wire(void *, uint32_t);
    void drop(Wired *);
    static gpu_system *wireUser(void *, uint64_t, uint32_t);
    static void logRefusal(void *, const char *, uint64_t);
    Wired *newWired(uint32_t);
    bool pin(Wired *, uint32_t);
    bool checkPages(Wired *, uint32_t, bool);
    static void tick(OSObject *, IOTimerEventSource *);
    static IOReturn interest(void *, void *, UInt32, IOService *, void *, vm_size_t);
    void halt();
    void cleanup();
    gpu_transfers pendingStats[2] = {}; // of the running job, and of a player's beside the desktop's
    gpu_transfers &statsOf() { return pendingStats[g->share.side && gpu_role(g) == GPU_PLAYER]; }
    gpu_status_ext metrics = {}, guestMetrics[GPU_OWNERS] = {};
    gpu_status_ext &metricsOf(unsigned role) { return role == GPU_DESKTOP ? metrics : guestMetrics[role]; }
    static void prepare(void *, const tvk_resolved_buffer *, uint32_t);
    uint64_t transfer(Shadow *, bool);
    void finish(bool);
    void finishBeside(bool); // the same for the channel that does not have the turn
    void finishAll(bool wait) { finish(wait); finishBeside(wait); }
    // A request must not trip over the fault of a job that is still running: that would be final for everybody.
    void look() {
        if (!gpu_trouble(g)) return;
        g->looked = 0; // now, not at the next millisecond
        for (auto &o : g->share.owner) o.looked = 0;
        finishAll(false);
    }
    // tvkside=1 and this is a player whose video channel is beside the desktop's: it waits for no turn.
    bool apart(unsigned role) const {
        return g->share.side && role == GPU_PLAYER &&
               (gpu_role(g) == GPU_PLAYER ? g->chid : g->share.owner[GPU_PLAYER].chid) == 2;
    }
    void closeID(uint32_t);
    void keepLost();
    IOReturn addMap(uint32_t, uint32_t, task_t, uint64_t *, bool);
    IOReturn dropMap(uint32_t, uint32_t, bool);
  public:
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *) override;
    IOService *probe(IOService *, SInt32 *) override;
    bool start(IOService *) override;
    void stop(IOService *) override;
    void free() override;
    IOReturn setPowerState(unsigned long, IOService *) override;
    IOReturn newUserClient(task_t, void *, UInt32, IOUserClient **) override;
};
OSDefineMetaClassAndStructors(TVKGPU, IOService)

class TVKGPUClient : public IOUserClient {
    OSDeclareDefaultStructors(TVKGPUClient)
    friend class TVKGPU;
    TVKGPU *dev = nullptr;
    task_t owner = nullptr;
    uint32_t id = 0;
    bool direct = false, app = false; // app: anyone but the desktop
    unsigned role = GPU_DESKTOP;
    // Our own programs are all called tvk-metal-something. Only named() lets one in, this just picks its place.
    static bool ours() {
        char name[33]={};
        proc_selfname(name,sizeof name);
        const char prefix[]="tvk-metal-";
        for (unsigned i=0;i<sizeof(prefix)-1;++i) if (prefix[i]!=name[i]) return false;
        return true;
    }
    // A name narrows rollout. Task identity and console membership are checked on every call.
    static bool named(task_t task) {
        if (!task || task!=current_task()) return false;
        char name[33]={};
        proc_selfname(name,sizeof name);
        // Root has no console session, and only root may load the video firmware: that one program, only with tvkvideo=1.
        if (!kauth_cred_getuid(kauth_cred_get())) {
            const char loader[]="tvk-metal-video";
            unsigned i=0;
            while (loader[i] && loader[i]==name[i]) ++i;
            return !loader[i] && !name[i] && arg("tvkvideo")==1 && privileged(task,false,false);
        }
        if (clientHasPrivilege(task,kIOClientPrivilegeLocalUser)!=kIOReturnSuccess) return false;
        // patina is a Firefox build that draws in its main process (2026-12-31).
        const char *exact[]={"firefox","patina","tvkaccelprobe"};
        for (auto word : exact) {
            unsigned i=0;
            while (word[i] && word[i]==name[i]) ++i;
            if (!word[i] && !name[i]) return true;
        }
        const char prefix[]="tvk-metal-";
        for (unsigned i=0;i<sizeof(prefix)-1;++i) if (prefix[i]!=name[i]) return false;
        return name[sizeof(prefix)-1]!=0;
    }
    void closeOnce();
    static bool privileged(task_t task, bool console, bool desktop) {
        if (!task || task != current_task()) return false;
        int uid = kauth_cred_getuid(kauth_cred_get());
        if (!uid)
            return clientHasPrivilege(task, kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
        // tvkdesktop=1 only: WindowServer (uid 88) needs no console right.
        // Callers pass desktop=true for type 0 clients, and for import only
        // when tvkimport=2 asks for it. Import reaches its own pages alone.
        // Its own switch decides alone: tvkconsole does not let it in.
        if (uid == 88) return desktop;
        return console && clientHasPrivilege(task, kIOClientPrivilegeLocalUser) == kIOReturnSuccess;
    }
    int request(const tvk_hdr *, size_t, void *, size_t);
    IOReturn video(IOExternalMethodArguments *);
    bool admitted() {
        return app ? named(owner) :
            privileged(owner, dev->allowConsole && !direct, dev->allowDesktop && !direct);
    }
  public:
    IOReturn externalMethod(uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *,
                            OSObject *, void *) override;
    IOReturn clientClose() override;
    IOReturn clientDied() override;
    void stop(IOService *) override;
    void free() override;
};
OSDefineMetaClassAndStructors(TVKGPUClient, IOUserClient)

#include "Present.inc"

// Reject even an apparently identity-mapped command if the service plane
// contains a DMA mapper. A changing registry is inconclusive. This conservative
// check can also reject mappers serving unrelated devices.
// So look again instead of giving up: on 2026-12-30 the input drivers were still
// attaching at start, one inconclusive walk refused all system memory, and the
// desktop came up with 32 MiB and crashed.
static bool mapperAbsent() {
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        if (attempt) IOSleep(5);
        auto it = IORegistryIterator::iterateOver(gIOServicePlane, kIORegistryIterateRecursively);
        if (!it) return false;
        bool any = false;
        while (auto entry = it->getNextObject()) {
            if (entry->metaCast("IOMapper")) {
                it->release();
                IOLog("TVKGPU: a DMA mapper is present\n");
                return false;
            }
            any = true;
        }
        bool still = it->isValid();
        it->release();
        if (any && still) {
            if (attempt) IOLog("TVKGPU: device registry settled after %u more looks\n", attempt);
            return true;
        }
    }
    IOLog("TVKGPU: device registry kept changing for a second, no DMA to system memory\n");
    return false;
}

// Null unless the chip and the machine can do DMA to plain physical pages now.
Wired *TVKGPU::newWired(uint32_t bytes) {
    if (wiredLost || !identity() || !mapperAbsent()) return nullptr;
    uint16_t cmd = pci->configRead16(kIOPCIConfigCommand);
    if (cmd == 0xffff || (cmd & 6) != 6) return nullptr;
    auto w = static_cast<Wired *>(IOMalloc(sizeof(Wired) + bytes / TVK_PAGE_SIZE * sizeof(uint64_t)));
    if (!w) return nullptr;
    bzero(w, sizeof(*w));
    w->size = bytes;
    w->dma = reinterpret_cast<uint64_t *>(w + 1);
    return w;
}

bool TVKGPU::pin(Wired *w, uint32_t bytes) {
    w->command = IODMACommand::withSpecification(IODMACommand::OutputHost64, 64,
                                                TVK_PAGE_SIZE, IODMACommand::kMapped);
    if (!w->command || w->command->setMemoryDescriptor(w->buffer) != kIOReturnSuccess) return false;
    w->attached = true;
    return checkPages(w, bytes, false);
}

bool TVKGPU::checkPages(Wired *w, uint32_t bytes, bool resume) {
    // The chip needs an identity path. Compare the mapped bus view to the
    // raw wired page at every offset. A successful probe alone is insufficient.
    for (UInt64 off = 0; off < bytes; off += TVK_PAGE_SIZE) {
        IOByteCount length = 0;
        UInt64 phys = w->buffer->getPhysicalSegment(off, &length, kIOMemoryMapperNone);
        UInt64 cursor = off;
        UInt32 count = 1;
        IODMACommand::Segment64 seg = {};
        const char *why = nullptr;
        if (!phys) why = "no physical page";
        else if (phys % TVK_PAGE_SIZE) why = "unaligned DMA page";
        else if (length < TVK_PAGE_SIZE) why = "short DMA segment";
        else if (phys >= (1ull << 40)) why = "DMA page at or above 2^40";
        else if (phys >= GPU_PHYS && phys < GPU_PHYS + scanout::Stolen)
            why = "DMA page in stolen memory";
        else if (w->command->gen64IOVMSegments(&cursor, &seg, &count) != kIOReturnSuccess)
            why = "DMA segment query failed";
        else if (count != 1) why = "split DMA segment";
        else if (cursor != off + TVK_PAGE_SIZE) why = "DMA segment cursor mismatch";
        else if (seg.fLength != TVK_PAGE_SIZE) why = "DMA segment length mismatch";
        else if (seg.fIOVMAddr != phys) why = "translated DMA page";
        if (why) {
            WIRELOG("TVKGPU: refusing DMA page 0x%llx at offset %llu: %s\n",
                  phys, (uint64_t)off, why);
            return false;
        }
        if (resume && w->dma[off / TVK_PAGE_SIZE] != phys) return false;
        w->dma[off / TVK_PAGE_SIZE] = phys;
    }
    return true;
}

// Give up on a buffer the core never saw. If its pages had to be kept, tell the
// core, so programs stop being offered system memory.
void TVKGPU::drop(Wired *w) {
    if (unwire(w)) g->system_lost = 1;
}

gpu_system *TVKGPU::wire(void *ctx, uint32_t bytes) {
    auto s = static_cast<TVKGPU *>(static_cast<Apertures *>(ctx));
    auto w = s->newWired(bytes);
    if (!w) return nullptr;
    auto buffer = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
        kIODirectionInOut | kIOMemoryKernelUserShared, bytes, TVK_PAGE_SIZE);
    w->buffer = buffer;
    if (!buffer || buffer->getLength() != bytes || !buffer->getBytesNoCopy()) {
        s->drop(w);
        return nullptr;
    }
    bzero(buffer->getBytesNoCopy(), bytes);
    if (!s->pin(w, bytes)) {
        s->drop(w);
        return nullptr;
    }
    return w;
}

// The caller's own memory, by its own virtual address, never a physical one and
// never another task's. prepare() wires every page for writing: it fails on a hole
// or a read-only mapping, and the pages cannot be reused until complete().
gpu_system *TVKGPU::wireUser(void *ctx, uint64_t address, uint32_t bytes) {
    auto s = static_cast<TVKGPU *>(static_cast<Apertures *>(ctx));
    task_t task = s->importTask;
    if (!task || task != current_task()) return nullptr;
    auto w = s->newWired(bytes);
    if (!w) {
        WIRELOG("TVKGPU: cannot wire import of %u bytes: identity or DMA path unavailable\n", bytes);
        return nullptr;
    }
    w->buffer = IOMemoryDescriptor::withAddressRange(address, bytes, kIODirectionInOut, task);
    if (!w->buffer || w->buffer->getLength() != bytes ||
        w->buffer->prepare(kIODirectionInOut) != kIOReturnSuccess) {
        WIRELOG("TVKGPU: cannot wire import at 0x%llx: descriptor failed\n", address);
        s->drop(w);
        return nullptr;
    }
    w->prepared = true;
    if (!s->pin(w, bytes)) {
        s->drop(w);
        return nullptr;
    }
    return w;
}

void TVKGPU::logRefusal(void *, const char *rule, uint64_t address) {
    IOLog("TVKGPU: refusing page 0x%llx: %s\n", address, rule);
}

bool TVKGPU::identity() {
    if (!pci || !barRange || pci->getDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0) != barRange ||
        pci->configRead32(kIOPCIConfigVendorID) != 0x08a010de) return false;
    uint16_t cmd = pci->configRead16(kIOPCIConfigCommand);
    return cmd != 0xffff && (cmd & 2) && barRange->getLength() >= 0x1000000;
}
bool TVKGPU::alone() {
    // The two firmware display nubs, and TVKAccel, which announces the GPU to macOS
    // without touching it (experimental, accel-driver/), with its TVKDeviceControl,
    // which only answers questions (refusing that one stopped every chip start on
    // 2026-12-28). Anything else could be a second driver on the chip.
    auto it = pci->getChildIterator(gIOServicePlane);
    if (!it) return false;
    bool ok = true;
    while (auto peer = it->getNextObject()) {
        if (peer != this && !peer->metaCast("IONDRVDevice") && !peer->metaCast("TVKAccel") &&
            !peer->metaCast("TVKDeviceControl")) { ok = false; break; }
    }
    ok = ok && it->isValid();
    it->release();
    return ok;
}
static uint64_t picture(gpu *d) {
    uint64_t h = 0;
    for (uint32_t a = 0x10000; a < 0x650000; a += 256)
        h = h * 1099511628211ull + ld(d, a);
    return h;
}
static int refuse(const char *why, uint32_t detail) {
    // New kernel code needs a restart, so a refusal must explain itself the first time.
    IOLog("TVKGPU: chip not touched, %s (%u)\n", why, detail);
    return -1;
}
// A start with the lid closed was refused as "display state (1)" (2026-12-28) with no way
// to tell which value differed. Reads only what the rule already reads, once per boot.
static void showDisplay(gpu *d) {
    static bool shown;
    if (shown) return;
    shown = true;
    IOLog("TVKGPU: display inst %x 61105c %x 610f7c %x size %x storage %x\n", rd(d,0x610010),
          rd(d,0x61105c), rd(d,0x610f7c), rd(d,0x610b1c), rd(d,0x610b24));
    for (unsigned h = 0; h <= 0x540; h += 0x540)
        for (uint32_t a : scanout::armed)
            if (rd(d,a+h) || rd(d,a+h-4))
                IOLog("TVKGPU: display %x armed %x queued %x\n", a+h, rd(d,a+h), rd(d,a+h-4));
}
int TVKGPU::safe(void *ctx) {
    TVKGPU *s = static_cast<TVKGPU *>(static_cast<Apertures *>(ctx));
    gpu *d = s->g;
    s->starved = false;
    if (s->level < 2 || !s->identity() || !s->alone() || rd(d,0) != 0x0af000a2 ||
        !scanout::boundsOK(d)) return refuse("identity, peers or memory bounds", s->alone());
    // After a real sleep the display is dead and its registers are noise. Nothing scans out of the arena, and the
    // mappings from before are still there.
    if (s->cold && s->front && s->arena) return 0;
    uint32_t bus = rd(d, 0x1100);
    if (!s->front) s->front = physical(0, 0x650000, false);
    // Every wider activation starts with a read-only mapping. Do not
    // clear a single page until both full-range samples agree.
    const bool wide = d->limit > GPU_END;
    const uint32_t bytes = d->limit - GPU_BASE;
    // A copy of the whole arena, to compare two samples with. A display wake asks for it again, and no memory then is no
    // reason to lose the chip (review 2027-01-02). Asked for before anything is remapped: the arena stays as it was.
    struct Copy { uint64_t *at; uint32_t bytes; ~Copy() { if (at) IOFree(at, bytes); } } copy{nullptr, bytes};
    for (unsigned attempt = 0; wide && !copy.at && attempt < 5; ++attempt) {
        if (attempt) IOSleep(100);
        copy.at = static_cast<uint64_t *>(IOMalloc(bytes));
    }
    if (wide && !copy.at) {
        s->starved = true;
        return refuse("arena comparison allocation", bytes);
    }
    if (wide && s->arena) {
        s->arena->release();
        s->arena = nullptr;
    }
    // Stores to the arena are combined (2026-12-30): uncached, every changed word of a batch and every word of a new
    // picture's clear was a bus transaction of its own. The chip sees them after the barrier in writeReg. Not beside
    // tvkdirect=1: a program's own uncached mapping of the same pages must not meet a second memory type.
    const bool combine = !s->allowDirect;
    if (!s->arena) s->arena = physical(GPU_BASE, bytes, !wide, !wide && combine);
    if (!s->front || !s->arena || bus == ~0u) return refuse("memory mapping or bus status", bus);
    // The console counts only when the accelerator chose the direct start. Asked here and not in start(), where the other
    // kext may not have decided yet (2026-12-30).
    if (!s->observed && s->proof) s->observed = directStart();
    unsigned cause = scanout::display(d, s->observed);
    if (cause && cause != scanout::UnknownBase) {
        showDisplay(d);
        return refuse("display state", cause);
    }
    auto src = reinterpret_cast<const volatile uint64_t *>(s->arena->getVirtualAddress());
    uint64_t initial = wide ? scanout::wideSample(src, bytes, copy.at, nullptr) : scanout::sample(d);
    uint64_t frame = picture(d);
    IOSleep(200);
    bool changed = frame != picture(d);
    for (unsigned i = 0; cause && !changed && i < 10; i++) {
        IOSleep(100);
        changed = frame != picture(d);
    }
    uint32_t difference = 0;
    uint64_t finalHash = wide ? scanout::wideSample(src, bytes, copy.at, &difference) : scanout::sample(d);
    if (wide) {
        IOLog("TVKGPU: arena [0x%x,0x%x) samples 0x%llx 0x%llx %s first_diff=0x%x\n",
              GPU_BASE, d->limit, initial, finalHash, difference ? "refused" : "stable", difference);
        if (difference) return -1;
    }
    if (initial != finalHash || scanout::display(d, changed || s->observed) ||
        !scanout::boundsOK(d) || !s->alone()) {
        return refuse("static desktop, unknown display base or changing arena", changed);
    }
    uint32_t after = rd(d,0x1100);
    if (after == ~0u || ((after & ~bus) & 8)) return refuse("new bus fault", after);
    if (wide) {
        s->arena->release();
        s->arena = physical(GPU_BASE, bytes, true, combine);
        if (!s->arena) return refuse("wider arena writable mapping", bytes);
    }
    if (changed) s->observed = true;
    return 0;
}

// Page-aligned shared data, page-sized grants, little-endian x86_64.
// Check two cached words per branch. Only store changed halves to stolen
// memory and advance the baseline from the same atomic snapshot.
static uint64_t uploadPairs(const uint32_t *data, uint32_t *before,
                            volatile uint32_t *vram, size_t size) {
    typedef uint64_t Pair __attribute__((may_alias));
    auto pairs = reinterpret_cast<const Pair *>(data);
    uint64_t bytes = 0;
    for (size_t k = 0; k < size / 8; ++k) {
        uint64_t pair = __atomic_load_n(pairs + k, __ATOMIC_RELAXED);
        uint64_t prior;
        __builtin_memcpy(&prior, before + 2*k, sizeof prior);
        if (pair == prior) continue;
        if (uint32_t(pair) != uint32_t(prior)) {
            vram[2*k] = uint32_t(pair);
            bytes += 4;
        }
        if ((pair >> 32) != (prior >> 32)) {
            vram[2*k+1] = uint32_t(pair >> 32);
            bytes += 4;
        }
        __builtin_memcpy(before + 2*k, &pair, sizeof pair);
    }
    return bytes;
}

// Cached shadow comparisons avoid uncached reads on upload. A GPU write
// can coincide with host edits to other bytes in the same aligned word.
uint64_t TVKGPU::transfer(Shadow *s, bool upload) {
    if (s->direct) {
        __sync_synchronize();
        return 0;
    }
    if (s->grant.cookie < GPU_USER || s->grant.cookie >= g->limit ||
        s->grant.size > g->limit - s->grant.cookie) return 0;
    bool writable = s->grant.access & TVK_ACCESS_WRITE;
    if (upload && !writable) return 0;
    auto data = static_cast<uint32_t *>(s->buffer->getBytesNoCopy());
    auto vram = words(arena) + (s->grant.cookie - GPU_BASE) / 4;
    uint64_t bytes = 0;
    if (upload) {
        bytes = uploadPairs(data, s->before, vram, s->grant.size);
    } else {
        // Page-aligned stolen RAM, never MMIO. One scalar 64-bit read per
        // pair of pixels. Do not touch SIMD/FPU state inside the kernel.
        bytes = s->grant.size;
        __sync_synchronize(); // combined memory may be read early, so not before the chip was seen idle
        auto src = reinterpret_cast<volatile const uint64_t *>(vram);
        for (size_t k = 0; k < bytes / 8; ++k) {
            uint64_t pair = src[k];
            if (!writable) {
                reinterpret_cast<uint64_t *>(data)[k] = pair;
                continue;
            }
            for (unsigned half = 0; half < 2; ++half) {
                size_t i = 2*k + half;
                uint32_t v = uint32_t(pair >> (32*half));
                uint32_t old = s->map ? s->before[i] : 0;
                if (!s->map) {
                    data[i] = v;
                } else if (old != v && !__atomic_compare_exchange_n(data+i, &old, v, false,
                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                    auto dst = reinterpret_cast<uint8_t *>(data + i);
                    for (unsigned j = 0; j < 4; ++j) {
                        uint8_t prior = s->before[i] >> (8*j);
                        __atomic_compare_exchange_n(dst+j, &prior, uint8_t(v >> (8*j)), false,
                                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);
                    }
                }
                s->before[i] = v;
            }
        }
    }
    __sync_synchronize();
    return bytes;
}

void TVKGPU::prepare(void *ctx, const tvk_resolved_buffer *buffers, uint32_t count) {
    auto dev = static_cast<TVKGPU *>(static_cast<Apertures *>(ctx));
    auto &stats = dev->statsOf();
    stats = {};
    uint64_t start = clockNS(nullptr);
    for (Shadow *s = dev->shadows; s; s = s->next) {
        if (dev->g->share.mode && s->client!=dev->g->s.active) continue;
        s->merge = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (buffers[i].cookie != s->grant.cookie) continue;
            // WRITE includes read-modify-write in TVK1.
            s->merge = buffers[i].access & TVK_ACCESS_WRITE;
            if (!s->direct && (s->grant.access & TVK_ACCESS_WRITE))
                stats.scanned_bytes += s->grant.size;
            stats.upload_bytes += dev->transfer(s, true);
            break;
        }
    }
    stats.upload_ns = clockNS(nullptr) - start;
}

// The firmware leaves the graphics core divided by 4 (2026-12-30: 0x20048=0x2200,
// 0x20064=0x40400002). tvkfull=1 only allows the run-time request: a release lasts
// FULL_SECONDS unless it is asked for again, and heat puts it back until the next start.
// tvkfull=3 lifts it by itself, in the same two steps, whenever the chip has been cooler
// than FULL_ASK_BELOW for FULL_CALM looks (she reads 84 C right after a start), and
// heat puts it back until she has cooled down. Any other reason to put it back (a
// sensor that makes no sense, a limiter of the chip) holds until the next start. Voltage and clocks are never touched.
// Only heatLock protects the field and the timer's MMIO lifetime.
// Power and control paths take the device lock first. The monitor never
// touches that lock, polls a fence, or schedules work on the submit loop.
enum { FULL_SECONDS = 120, FULL_ASK_BELOW = 80, FULL_TRIP = 85, FULL_CALM = 3 };

// tvkidle=1 or 2 (with tvkfull=3, off without it): after two seconds with no work the
// divider goes back to half (1) or quarter speed (2, where the firmware leaves the chip),
// and the next job lifts it before it is submitted. No PLL, voltage or memory clock is
// touched: all four speed levels in this chip's BIOS share one voltage (2026-12-31).
static constexpr uint64_t IDLE_NS = 2000000000ull;

bool TVKGPU::divider(uint32_t field) {
    uint32_t old = rd(g,0x20064);
    if (old == ~0u) return false;
    uint32_t next = (old & ~7u) | field;
    if (next != old) wr(g,0x20064,next);
    uint32_t value = rd(g,0x20064);
    IOLog("TVKGPU: core divider 20064 %08x -> %08x, 20048 %08x, %u C\n",
          old,value,rd(g,0x20048),rd(g,0x20400));
    return value == next;
}

void TVKGPU::restoreFull() {
    if (!fullActive) return;
    if (identity() && rd(g,0)==g->s.boot0 && divider(TVK_FULL_BACK)) {
        fullActive = false;
        seconds = 0;
    } else {
        tripped = true;
        IOLog("TVKGPU: core divider not confirmed back\n");
    }
}

// The sensor must already be on, we never set it up. The chip's own critical
// threshold must be plausible too, because it is the protection behind ours.
bool TVKGPU::cool(uint32_t most) {
    uint32_t sensor = rd(g,0x20008), degrees = rd(g,0x20400), critical = rd(g,0x20480),
             status = rd(g,0x20048);
    if (critical < most + 10 && critical >= 60) most = critical - 10;
    if ((sensor & 0x80008000) == 0x80000000 && degrees >= 15 && degrees < most &&
        critical >= 60 && critical <= 130 && status != ~0u && !(status & 0x900)) return true;
    IOLog("TVKGPU: core divider refused: 20400=%08x 20480=%08x 20008=%08x 20048=%08x limit %u\n",
          degrees,critical,sensor,status,most);
    return false;
}

void TVKGPU::monitor(OSObject *owner, IOTimerEventSource *) {
    auto s = static_cast<TVKGPU *>(owner);
    IOLockLock(s->heatLock);
    if (s->fullActive && !s->heatParked) {
        if (!s->identity() || rd(s->g,0)!=s->g->s.boot0) {
            s->tripped = true;
            IOLog("TVKGPU: core divider: lost device access\n");
        } else {
            if (!s->tripped && !s->cool(FULL_TRIP)) {
                const uint32_t degrees = rd(s->g,0x20400);
                s->tripped = true;
                s->slowed = false;
                // The same checks with a wider limit: does only the temperature stand in the way?
                s->hot = degrees >= FULL_ASK_BELOW - 10 && s->cool(130);
            }
            if (s->tripped || (!s->always && s->seconds <= 1)) s->restoreFull();
            else if (!s->always) --s->seconds;
            if (s->fullActive && s->idle) {
                const uint64_t now = clockNS(nullptr);
                // Read without the device lock: a stale value only moves the slowdown by a second.
                if (gpu_busy(s->g)) s->lastWork = now;
                else if (now - s->lastWork >= IDLE_NS && (rd(s->g,0x20064) & 7) < s->idle) {
                    s->slowed = true;
                    if (s->idle == TVK_FULL_BACK) s->restoreFull();
                    else if (!s->divider(s->idle)) { s->tripped = true; s->restoreFull(); }
                }
            }
            // Without the next look there is no guard, so do not stay released.
            if (s->fullActive && s->heatTimer->setTimeoutUS(1000000)) s->restoreFull();
        }
    }
    IOLockUnlock(s->heatLock);
}

// Called with the device lock held from the ordinary once-in-a-while tick, because a step
// needs the engine idle between submits. A busy engine only means: next time.
void TVKGPU::keepLifted() {
    if (!heatAttached || !always || g->s.lost || g->shutdown || gpu_busy(g)) return;
    const uint64_t now = clockNS(nullptr);
    if (now < nextLook) return;
    nextLook = now + 1000000000ull;
    IOLockLock(heatLock);
    const uint32_t field = heatParked || slowed ? 0u : rd(g,0x20064) & 7; // slowed: the next job lifts it
    if (field && field <= TVK_FULL_BACK && (!tripped || (hot && !fullActive))) {
        const uint32_t degrees = rd(g,0x20400);
        calm = degrees >= 15 && degrees < FULL_ASK_BELOW ? calm + 1 : 0;
        if (calm >= FULL_CALM) {
            tripped = hot = false; // it has cooled down; cool() still decides
            const int rc = stepFull(field - 1);
            if (rc && rc != TVK_E_BUSY) calm = 0;
        }
    }
    IOLockUnlock(heatLock);
}

// One step at a time: 2 to 1, 1 to 0. Only between submits, with the engine idle or off.
int TVKGPU::stepFull(uint32_t field) {
    if (tripped || heatParked || !identity() || !alone() ||
        rd(g,0)!=g->s.boot0 || !scanout::boundsOK(g)) return TVK_E_DEVICE;
    uint32_t now = rd(g,0x20064) & 7;
    if (now > TVK_FULL_BACK || now > field + 1 || now < field) return TVK_E_INVALID;
    if (gpu_busy(g)) return TVK_E_BUSY;
    if (now != field) {
        // hw/chip.c preflight signature: never touch GR status when it is unpowered.
        uint32_t mc = rd(g,0x200);
        if (rd(g,0x1540)!=0xf7030003) return TVK_E_DEVICE;
        if (!g->s.up) {
            if (mc != 0xc0912111 || (rd(g,0x2500)&1)) return TVK_E_BUSY;
        } else if ((mc & 0x201000)!=0x201000 || rd(g,0x400380) || rd(g,0x400384) ||
                   rd(g,0x400388) || rd(g,0x400700)) return TVK_E_BUSY;
    }
    if (!cool(FULL_ASK_BELOW)) return TVK_E_DEVICE;
    fullActive = true;
    seconds = FULL_SECONDS;
    if (!heatTimer->setTimeoutUS(1000000) && (now == field || divider(field))) return TVK_OK;
    tripped = true;
    restoreFull();
    return TVK_E_DEVICE;
}

// Called with the device lock held before a job goes to the chip, so nothing else is running.
// If a step is refused (warm, busy) the job runs slowly and the next one tries again.
void TVKGPU::working() {
    if (!idle) return;
    IOLockLock(heatLock);
    lastWork = clockNS(nullptr);
    if (slowed && !heatParked) {
        uint32_t field = rd(g,0x20064) & 7;
        while (field && !stepFull(field - 1)) --field;
        slowed = field != 0;
    }
    IOLockUnlock(heatLock);
}

void TVKGPU::suspendFull() {
    if (!heatAttached || heatParked) return;
    IOLockLock(heatLock);
    restoreFull();
    heatParked = true;
    slowed = false;
    calm = 0;
    IOLockUnlock(heatLock);
}

// Never released again by itself: that takes a new request.
void TVKGPU::wakeFull() {
    if (!heatAttached || !heatParked || sleeping || !online || g->s.lost) return;
    IOLockLock(heatLock);
    heatParked = false;
    restoreFull(); // only if the way back was not confirmed before
    IOLockUnlock(heatLock);
}

int TVKGPU::controlFull(unsigned action, tvk_full_reply *reply) {
    if (!heatAttached) return TVK_E_PERM;
    if (g->s.lost || g->shutdown || heatParked) return TVK_E_DEVICE;
    IOLockLock(heatLock);
    int rc = TVK_OK;
    if (action == TVK_FULL_BACK) {
        restoreFull();
        if (fullActive) rc = TVK_E_DEVICE;
    } else if (action != TVK_FULL_STATE) rc = stepFull(action);
    *reply = {rd(g,0x20064) & 7,tripped,seconds,rd(g,0x20400)};
    IOLockUnlock(heatLock);
    return rc;
}

void TVKGPU::keepLost() {
    if (g->s.lost && !pinned) {
        suspendFull();
        // Hardware may still DMA. Keep this instance and its reservations until reboot.
        pinned = true;
        retain();
        IOLog("TVKGPU: device lost, reason 0x%x, retaining arena until reboot. fifo 0x%x trap 0x%x 0x%x vm 0x%x by 0x%x 0x%x active %u copy 0x%x 0x%x 0x%x 0x%x 0x%x slot 0x%x=0x%x held 0x%x more 0x%x\n",
              g->s.reason, g->s.value[6], g->s.value[20], g->s.value[21], g->s.value[2], g->vm_fault[2], g->vm_fault[1],
              g->s.active & 0xffff,
              g->s.value[23], g->s.value[12], g->s.value[13], g->s.value[14], g->s.value[15],
              g->s.reg[7], g->s.value[7], g->s.value[8], g->slot_more);
        IOLockWakeup(lock, g, false);
    }
}

void TVKGPU::finish(bool wait) {
    if (!g->pending || g->s.lost) return;
    unsigned before = g->resets;
    const uint32_t more = g->slot_more;
    if (wait) gpu_sync(g);
    else gpu_poll(g);
    if (more != g->slot_more) IOLog("TVKGPU: the channel table shows bits 0x%x beside ours\n", g->slot_more);
    if (!g->pending && !gpu_app(g)) quiet=mach_absolute_time();
    if (before != g->resets)
        // nouveau nv50_fb_intr: the address is in words 3 to 5, bit 8 of word 5 says read. A write below 4 GiB leaves
        // word 5 at zero, so the channel in words 1 and 2 tells whether there is a record.
        IOLog("TVKGPU: reset %u failed batch %llu reason %x trap %x fault %s %02x%04x%04x\n", g->resets, g->s.completed,
              g->s.reason, g->s.value[21], !(g->vm_fault[1] | g->vm_fault[2]) ? "none" : g->vm_fault[5] & 0x100 ? "read" : "write",
              g->vm_fault[5] & 0xff, g->vm_fault[4] & 0xffff, g->vm_fault[3] & 0xffff);
    else if (!g->pending && !g->s.lost && !(gpu_app(g) && g->share.owner[gpu_role(g)].failed)) {
        auto &pendingStats = statsOf();
        uint64_t start = clockNS(nullptr);
        for (Shadow *s = shadows; s; s = s->next)
            if (s->merge && (!g->share.mode || s->client==g->s.active)) pendingStats.merge_bytes += transfer(s, false);
        pendingStats.merge_ns = clockNS(nullptr) - start;
        auto &metrics=metricsOf(gpu_role(g));
        metrics.last = pendingStats;
        ++metrics.batches;
        auto &t = metrics.total;
        t.scanned_bytes += pendingStats.scanned_bytes;
        t.upload_bytes += pendingStats.upload_bytes;
        t.upload_ns += pendingStats.upload_ns;
        t.merge_bytes += pendingStats.merge_bytes;
        t.merge_ns += pendingStats.merge_ns;
    }
    keepLost();
    if (!g->pending) IOLockWakeup(lock, g, false);
}

// In our books only: the chip is not touched, and whoever had the turn has it again afterwards.
void TVKGPU::finishBeside(bool wait) {
    const unsigned other = gpu_beside(g);
    if (other == GPU_OWNERS || !g->share.owner[other].pending || g->s.lost) return;
    const unsigned had = gpu_turn(g, other);
    finish(wait);
    gpu_turn(g, had);
}

IOReturn TVKGPU::addMap(uint32_t client, uint32_t type, task_t task, uint64_t *out, bool direct) {
    if (level != 3 || g->s.active != client || g->s.lost) return kIOReturnNotOpen;
    finish(true);
    if (g->s.lost) return kIOReturnNotOpen;
    Shadow *s = static_cast<Shadow *>(IOMalloc(sizeof(Shadow)));
    if (!s) return kIOReturnNoMemory;
    bzero(s, sizeof(*s));
    auto &m = s->grant;
    if (tvk_mapping_take(&g->core, client, type, &m)) {
        IOFree(s, sizeof(*s));
        return kIOReturnBadArgument;
    }
    s->type = type;
    s->client = client;
    s->next = shadows;
    shadows = s;
    bool write = m.access & TVK_ACCESS_WRITE;
    if (gpu_is_scatter(g, m.cookie)) {
        dropMap(client, type, false);
        return kIOReturnBadArgument;
    }
    if (m.cookie >= GPU_SYS) {
        for (auto e = g->system; e; e = e->next) {
            if (e->va != m.cookie || e->size != m.size || e->imported) continue;
            // The core map reference keeps Wired alive through unmap.
            auto b = static_cast<Wired *>(e)->buffer;
            s->direct = true;
            s->map = b->createMappingInTask(task, 0, kIOMapAnywhere | (write ? 0 : kIOMapReadOnly));
            if (s->map && s->map->getAddress() && s->map->getLength() == m.size) {
                out[0] = s->map->getAddress();
                out[1] = m.size;
                return kIOReturnSuccess;
            }
            break;
        }
    }
    if (arena && m.size && !((m.cookie | m.size) & (TVK_PAGE_SIZE - 1)) &&
        m.cookie >= GPU_USER && m.cookie < g->limit && m.size <= g->limit - m.cookie) {
        if (direct && allowDirect && m.cookie >= GPU_END &&
            m.cookie + m.size <= GPU_DIRECT_END) {
            // The core has already rejected tiled, foreign, and duplicate
            // grants. Never expose a prefix page, even on a failed map.
            auto range = IODeviceMemory::withRange(GPU_PHYS + m.cookie, m.size);
            if (range) {
                s->map = range->createMappingInTask(task, 0, kIOMapAnywhere |
                    kIOMapUnique | kIOMapInhibitCache | (write ? 0 : kIOMapReadOnly));
                range->release();
            }
            if (s->map) {
                if (!exposed) {
                    retain();
                    exposed = true;
                }
                for (uint64_t at = m.cookie; at < m.cookie + m.size; at += TVK_PAGE_SIZE)
                    gpu_expose(g, (at - GPU_END) / TVK_PAGE_SIZE);
                s->direct = true;
                if (s->map->getAddress() && s->map->getLength() == m.size) {
                    out[0] = s->map->getAddress();
                    out[1] = m.size;
                    return kIOReturnSuccess;
                }
            }
            dropMap(client, type, false);
            return kIOReturnNoResources;
        }
        s->buffer = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
                        kIODirectionInOut | kIOMemoryKernelUserShared, m.size, TVK_PAGE_SIZE);
        if (write) s->before = static_cast<uint32_t *>(IOMalloc(m.size));
        if (s->buffer && s->buffer->getBytesNoCopy() && (!write || s->before)) {
            transfer(s, false);
            s->map = s->buffer->createMappingInTask(task, 0, kIOMapAnywhere |
                                                    (write ? 0 : kIOMapReadOnly));
            if (s->map && s->map->getAddress() && s->map->getLength() == m.size) {
                out[0] = s->map->getAddress();
                out[1] = m.size;
                return kIOReturnSuccess;
            }
        }
    }
    dropMap(client, type, false);
    return kIOReturnNoResources;
}

IOReturn TVKGPU::dropMap(uint32_t client, uint32_t type, bool save) {
    Shadow **slot = &shadows;
    while (*slot && ((*slot)->client != client || (*slot)->type != type)) slot = &(*slot)->next;
    Shadow *s = *slot;
    if (!s) return kIOReturnBadArgument;
    if (save) {
        finish(true);
        if (!g->s.lost) transfer(s, true);
    }
    *slot = s->next;
    if (s->map) {
        s->map->unmap();
        s->map->release();
    }
    if (s->buffer) s->buffer->release();
    if (s->before) IOFree(s->before, s->grant.size);
    int rc = g->share.mode ? gpu_finish_mapping(g,s->grant.ref) : tvk_unmapped(&g->core, s->grant.ref);
    IOFree(s, sizeof(*s));
    keepLost();
    return rc ? kIOReturnBadArgument : kIOReturnSuccess;
}

void TVKGPU::closeID(uint32_t client) {
    if (g->share.mode) {
        unsigned role=GPU_DESKTOP;
        while (role<GPU_OWNERS && client!=g->share.owner[role].id) ++role;
        if (!client || role==GPU_OWNERS) return;
        if (role!=GPU_DESKTOP && grace) {
            uint64_t ns;
            absolutetime_to_nanoseconds(away,&ns);
            (void)ns; // stand-in IOLog discards arguments
            IOLog("TVKGPU: app made way %llu times, %llu to the limit, %llu ms in all\n",held,forced,ns/1000000);
        }
        if (parked && !g->s.lost) {
            (role==GPU_DESKTOP ? deferredClose : deferredGuest[role])=client;
            if (!sleeping) resume();
            return;
        }
        finishAll(true);
        if (g->share.owner[role].initialized && !choose(client)) { keepLost(); return; }
        if (role==GPU_DESKTOP) releasePictures();
        for (Shadow *s=shadows,*next; s; s=next) {
            next=s->next;
            if (s->client==client) dropMap(client,s->type,false);
        }
        auto &stats=metricsOf(role);
        bzero(&stats,sizeof stats);
        if (gpu_depart(g,role)) g->s.lost=1;
        keepLost();
        // A fault or a hang beside the desktop switched the engines off. With that player gone the next one may have them.
        if (g->share.side && g->s.up) reloadVideo();
        IOLockWakeup(lock,g,false);
        return;
    }
    if (client && client == g->s.active && parked && !g->s.lost) {
        deferredClose = client;
        if (!sleeping) resume();
        return;
    }
    if (g->s.active == client) {
        finish(true);
        releasePictures();
        while (shadows) dropMap(shadows->client, shadows->type, false);
    }
    gpu_close(g, client);
    keepLost();
    IOLockWakeup(lock, g, false);
}

void TVKGPU::tick(OSObject *owner, IOTimerEventSource *source) {
    auto s = static_cast<TVKGPU *>(owner);
    IOLockLock(s->lock);
    if (s->online && gpu_busy(s->g)) {
        s->finishAll(false);
        if (gpu_busy(s->g) && !s->g->s.lost && source->setTimeoutUS(TICK_US))
            s->finishAll(true);
    }
    if (s->online) s->keepLifted();
    IOLockUnlock(s->lock);
}

// Only the kernel-owned page directory and leaves. Never replay an old
// physical address into a changed VM or re-sample mutable user buffers.
bool TVKGPU::checkVM(bool compare) {
    unsigned i = 0;
    for (unsigned part = 0; part < 2; ++part) {
        uint32_t base = !part ? GPU_INST+0x200 : g->core.system_limit ? GPU_USER : GPU_PT;
        uint32_t size = !part ? 0x4000 : g->core.system_limit ? GPU_FULL_PT : 0x40000;
        for (uint32_t off = 0; off < size; off += 4, ++i) {
            uint32_t word = ld(g, base + off);
            if (compare && vmImage[i] != word) return false;
            vmImage[i] = word;
        }
    }
    return true;
}

void TVKGPU::park() {
    if (parked || g->s.lost) return;
    if (g->s.up) finishAll(true); // retire and merge under the same lock as the timer
    suspendFull();
    if (!g->s.up || g->s.lost) return;
    if (g->share.mode) {
        uint32_t desk=g->share.owner[GPU_DESKTOP].id;
        if (desk && g->show_slots && choose(desk)) settleAll();
        if (gpu_power(g,vmImage,0)) { g->s.lost=1; keepLost(); return; }
        parked=true;
        return;
    }
    if (g->show_slots) settleAll();
    resumeRef = g->s.bound ? g->ref : 0;
    if ((resumeRef && !gpu_channel_stop(g, resumeRef)) || gpu_down(g)) {
        g->s.lost = 1;
        keepLost();
        return;
    }
    g->s.up = 0;
    checkVM(false);
    parked = true;
    IOLog("TVKGPU: quiesced, active %u\n", g->s.active);
}

// The chip side only, through the same reads and writes as everything else.
struct TVKWakeIo {
    gpu *d;
    uint32_t rd(uint32_t a) const { return ::rd(d, a); }
    void wr(uint32_t a, uint32_t v) { ::wr(d, a, v); }
    void delay(unsigned us) { IODelay(us); }
    // The VGA ports are a byte wide; a wider write would touch the port's neighbours.
    volatile uint8_t *bytes() const {
        auto m = static_cast<Apertures *>(d->io.ctx);
        return m->bar && m->level >= 2 ? reinterpret_cast<volatile uint8_t *>(words(m->bar)) : nullptr;
    }
    uint8_t rd8(uint32_t a) const { return bytes() && a < 0x1000000 ? bytes()[a] : 0xff; }
    void wr8(uint32_t a, uint8_t v) { if (bytes() && a < 0x1000000) { bytes()[a] = v; __sync_synchronize(); } }
};

// One line per register. A "FAULT" line names the access that set the bus fault bit and what the bus recorded.
// Sent to whoever watches this service after it wrote saved registers back. The saved light is the one of the sleeping
// display, and macOS may have asked for light again before the restore ran (review 2027-01-02). Panel.inc has the number.
#define TVK_MESSAGE_CHIP_RESTORED iokit_vendor_specific_msg(1)

static void wakeSay(const char *name, uint32_t at, uint32_t was, uint32_t found, uint32_t now) {
    IOLog("TVKGPU wake: %s %06x before %08x cold %08x now %08x\n", name, at, was, found, now);
}

static_assert(uint32_t(TVKRelight::Own) == uint32_t(scanout::OwnTable) && TVKRelight::Push == TVKRelight::Own + 0x10000, "one place");
static uint32_t displayTable[TVKRelight::Table]; // there is one 320M

void TVKGPU::sleepNow() {
    if (wakeSwitch) {
        TVKWakeIo io{g};
        wakeState.save(io, wakeSay); // while everything is still on
        relight.table = displayTable;
        relight.save(io, wakeSay);
        uint32_t watch[TVKWake::Watch];
        const unsigned count = TVKWake::watched(watch);
        for (unsigned i = 0; i < count; i += 4) // what the screen step starts from
            IOLog("TVKGPU wake: had %06x %08x, %06x %08x, %06x %08x, %06x %08x\n",
                  watch[i], wakeState.seen[i], watch[(i+1)%count], wakeState.seen[(i+1)%count],
                  watch[(i+2)%count], wakeState.seen[(i+2)%count], watch[(i+3)%count], wakeState.seen[(i+3)%count]);
        IOLog("TVKGPU wake: saved the registers\n");
        TVKRelight::tell(io, TVKRelight::Busy); // until the screen is back
    }
    sleeping = true;
    park();
}

void TVKGPU::relightPanel() {
    TVKWakeIo io{g};
    if (relight.light(io, reinterpret_cast<const uint8_t *>(biosImage), biosSize, wakeState, wakeSay))
        IOLog("TVKGPU wake: screen taken by the display engine\n");
    else
        IOLog("TVKGPU wake: screen not restored\n");
    TVKRelight::tell(io, TVKRelight::inUse(io));
    messageClients(TVK_MESSAGE_CHIP_RESTORED); // the panel's scripts may have set the light again
}

// Under the device lock.
int TVKGPU::startVideo(const uint32_t *images) {
    static const uint32_t size[3] = {VideoFirst, VideoSecond, VideoThird};
    gpu_video_fw fw[3];
    for (unsigned e = 0; e < 3; e++) {
        fw[e].image = images;
        fw[e].bytes = size[e];
        images += size[e] / 4;
    }
    return gpu_video_start(g, fw);
}

void TVKGPU::keepVideo(uint32_t *images) {
    if (videoImages) IOFree(videoImages, VideoBytes);
    videoImages = images;
}

// After every wake of the chip, and when a request starts it again. A failure leaves video off and the desktop alone.
void TVKGPU::reloadVideo() {
    if (!videoImages || g->video_mc || g->s.lost) return;
    if (startVideo(videoImages)) IOLog("TVKGPU: video did not come back after the chip was off\n");
    else IOLog("TVKGPU: video back after the chip was off\n");
}

void TVKGPU::resume() {
    if (sleeping) return;
    TVKWakeIo io{g};
    if (wakeSwitch && wakeState.saved && wakeState.cold(io)) {
        IOLog("TVKGPU wake: the chip is cold, putting registers back\n");
        pci->configWrite16(kIOPCIConfigCommand, pci->configRead16(kIOPCIConfigCommand) | 6); // memory and bus master
        const bool posted = TVKRelight::post(io, reinterpret_cast<const uint8_t *>(biosImage), biosSize, wakeSay);
        if (posted) IOLog("TVKGPU wake: start-up scripts done\n");
        else IOLog("TVKGPU wake: start-up scripts incomplete\n");
        wakeState.restore(io, wakeSay);
        messageClients(TVK_MESSAGE_CHIP_RESTORED); // the panel's light: see chipRestored in the accelerator's Panel.inc
        cold = true;
        woke = true;
    } else if (wakeSwitch && wakeState.saved) {
        TVKRelight::tell(io, TVKRelight::inUse(io)); // it never lost its power
        // Done with what was saved, or every request would set the word again until the next cold wake
        // (review 2027-01-01). The next sleep saves anew.
        wakeState.saved = false;
    }
    if (!parked) {
        // It slept while the chip was not up, or lost: park() left early and there is nothing to bring back. The
        // registers of a cold chip were still put back above, so the panel and the two flags need their wake too.
        // Without this the panel stayed dark, the display word stayed at Busy, and a cold that stayed true made the
        // next start skip its display checks (review 2027-01-01).
        if (cold) {
            IOLog("TVKGPU wake: the chip was not running when it slept, lost %u\n", g->s.lost);
            relightPanel();
            cold = false;
        }
        wakeFull();
        return;
    }
    parked = false;
    // A colour change the panel has not taken yet reads as a queued flip for a frame or two. One look at that moment
    // cost the chip for the rest of the session, so look for about 100 ms before giving up (review 2027-01-02).
    unsigned shown = 0; // cold: nothing is scanned out
    for (unsigned i = 0; !cold && (shown = scanout::display(g, observed)) && i < 10; ++i) IOSleep(10);
    // No access through a stale mapping after an ownership refusal.
    bool ok = !g->s.lost && identity() && alone() && rd(g,0)==g->s.boot0 &&
              scanout::boundsOK(g) && !shown &&
              (!g->system || (mapperAbsent() && (pci->configRead16(kIOPCIConfigCommand)&4)));
    for (auto p = g->system; ok && p; p = p->next)
        ok = checkPages(static_cast<Wired *>(p), p->size, true);
    // Pictures moved out to normal memory are kept apart from that list, and the chip's tables point at their pages
    // too (review 2027-01-01). Moving needs system memory, whose mapper and bus master checks are above.
    for (unsigned i = 0; ok && i < GPU_MOVE_SLOTS; ++i)
        if (auto p = g->move[i].sys) ok = checkPages(static_cast<Wired *>(p), p->size, true);
    if (g->share.mode) {
        starved = false;
        const bool up = ok && !gpu_power(g,vmImage,1);
        if (cold) {
            IOLog("TVKGPU wake: checks %d, chip %s, reason 0x%x\n", ok, up ? "up" : "not up", g->s.reason);
            relightPanel();
        }
        cold = false;
        if (!up && ok && starved && !g->s.lost) {
            // gpu_power stopped before it touched the chip. It stays parked, and the next wake or request tries again.
            parked = true;
            IOLog("TVKGPU: no memory to check the chip, left off for now\n");
            return;
        }
        if (!up) { g->s.lost=1; keepLost(); return; }
        wakeFull();
        reloadVideo();
        for (auto &guest : deferredGuest) if (guest) { uint32_t id=guest; guest=0; closeID(id); }
        if (deferredClose) { uint32_t id=deferredClose; deferredClose=0; closeID(id); }
        return;
    }
    const bool failed = !ok || !checkVM(true) || gpu_preflight(g) || gpu_restart(g,resumeRef);
    if (cold) {
        IOLog("TVKGPU wake: checks %d, chip %s, reason 0x%x\n", ok, failed ? "not up" : "up", g->s.reason);
        relightPanel();
    }
    cold = false;
    if (failed) {
        if (!g->s.lost) g->s.reason = 0xd012;
        g->s.lost = 1;
        keepLost();
    } else {
        g->rebind = resumeRef != 0;
        wakeFull();
        reloadVideo();
        IOLog("TVKGPU: resumed, active %u rebind %u\n", g->s.active, g->rebind);
    }
    if (deferredClose) {
        uint32_t client = deferredClose;
        deferredClose = 0;
        closeID(client);
    }
}

// System sleep excludes all caller MMIO. Display sleep is idle power
// management only. Offscreen clients may wake GR without lighting the panel.
bool TVKGPU::available() {
    if (!online) return false;
    if (sleeping) {
        uint64_t delta;
        nanoseconds_to_absolutetime(TVK_MAX_WAIT_NS,&delta);
        uint64_t end = mach_absolute_time()+delta;
        while (online && sleeping && mach_absolute_time()<end)
            if (IOLockSleepDeadline(lock,g,end,THREAD_ABORTSAFE)!=THREAD_AWAKENED) break;
        if (!online || sleeping) {
            IOLog("TVKGPU: wake wait interrupted or timed out\n");
            return false;
        }
    }
    resume();
    return !parked; // still parked: the chip was not brought back, so nothing may run on it (review 2027-01-02)
}

bool TVKGPU::foundDisplay(void *target, void *, IOService *service, IONotifier *) {
    auto d = static_cast<TVKGPU *>(target);
    auto note = service->registerInterest(gIOGeneralInterest,displayInterest,d,nullptr);
    IOLockLock(d->lock);
    if (note && d->online && !d->displayPower) {
        d->displayPower = note;
        note = nullptr;
        IOLog("TVKGPU: watching display power\n");
    }
    IOLockUnlock(d->lock);
    if (note) note->remove();
    return true;
}

IOReturn TVKGPU::displayInterest(void *target, void *, UInt32 msg, IOService *, void *, vm_size_t) {
    auto d = static_cast<TVKGPU *>(target);
    IOLockLock(d->lock);
    if (d->online && msg == kIOMessageDeviceWillPowerOff && !d->dark) {
        d->dark = true;
        if (!d->sleeping) d->park();
    } else if (d->online && msg == kIOMessageDeviceHasPoweredOn && d->dark) {
        d->dark = false;
        d->resume();
    }
    IOLockUnlock(d->lock);
    return kIOReturnSuccess;
}

void TVKGPU::halt() {
    IOLockLock(lock);
    if (online) {
        online = false;
        if (heatAttached && !heatParked) {
            finish(true);
            suspendFull();
        }
        if (!g->s.active) releasePictures();
        if (parked) { parked = false; g->s.lost = 1; }
        if (g->share.mode) {
            closeID(g->share.owner[GPU_PLAYER].id);
            closeID(g->share.owner[GPU_APP].id);
            closeID(g->share.owner[GPU_DESKTOP].id);
        } else if (g->s.active) closeID(g->s.active);
        // Only a desktop that closes lets go of the screen's pictures. With an app on the chip and no desktop, their
        // descriptors stayed retained (review 2027-01-01). After the above this does nothing.
        releasePictures();
        gpu_shutdown(g);
        keepLost();
        IOLockWakeup(lock, g, false);
    }
    IOLockUnlock(lock);
}

IOReturn TVKGPU::interest(void *target, void *, UInt32 msg, IOService *, void *, vm_size_t) {
    auto d = static_cast<TVKGPU *>(target);
    if (msg == kIOMessageSystemWillPowerOff || msg == kIOMessageSystemWillRestart ||
        (msg == kIOMessageSystemWillSleep && !d->g->recover)) {
        d->halt();
    } else if (d->g->recover) {
        IOLockLock(d->lock);
        // This message comes long before the machine sleeps (90 s on the test Mac, 2026-12-31), and parking here made
        // WindowServer wait, time out and lose its device. setPowerState parks, when the power really goes.
        if (d->online && msg == kIOMessageSystemWillSleep && !d->sleeping) {
            d->going = true;
            IOLog("TVKGPU: sleep announced, %s\n", d->powered ? "serving until power goes" : "no power changes, parking now");
            if (!d->powered) d->sleepNow();
        } else if (d->online && (msg == kIOMessageSystemHasPoweredOn || msg == kIOMessageSystemWillNotSleep)) {
            d->going = false;
            if (d->sleeping) {
                d->sleeping = false;
                d->resume();
                IOLockWakeup(d->lock,d->g,false);
            }
        }
        IOLockUnlock(d->lock);
    }
    return kIOReturnSuccess;
}

// The display part of the wake once more (Replay.h). The device lock keeps the chip's own work and the register
// window away; the screen driver is not held off, so try with nothing being drawn.
IOReturn TVKGPU::replay(uint64_t number) {
    TVKReplay r;
    if (!TVKReplay::read(number, r)) return kIOReturnBadArgument;
    IOLockLock(lock);
    IOReturn result = kIOReturnNotReady;
    if (online && wakeSwitch && woke && !sleeping && !going && identity()) {
        finishAll(true);
        if (!gpu_busy(g) || g->s.lost) {
            ++replays;
            IOLog("TVKGPU wake: replay %u: inst %08x table %u route %u reset %u script %u\n",
                  replays, r.inst, r.variant, r.route, r.reset, r.script);
            TVKWakeIo io{g};
            relight.table = displayTable;
            TVKRelight::tell(io, TVKRelight::Busy);
            const bool lit = r.run(io, reinterpret_cast<const uint8_t *>(biosImage), biosSize, wakeState, relight, wakeSay);
            IOLog("TVKGPU wake: replay %u: %s\n", replays, lit ? "screen taken" : "screen not restored");
            TVKRelight::tell(io, TVKRelight::inUse(io));
            messageClients(TVK_MESSAGE_CHIP_RESTORED); // a replay writes the light saved at sleep too
            result = lit ? kIOReturnSuccess : kIOReturnIOError;
        }
    }
    IOLockUnlock(lock);
    return result;
}

// The one property that can be set: TVKReplayWake. No user client, which screen sharing would refuse.
IOReturn TVKGPU::setProperties(OSObject *properties) {
    auto dictionary = OSDynamicCast(OSDictionary, properties);
    auto number = dictionary ? OSDynamicCast(OSNumber, dictionary->getObject("TVKReplayWake")) : nullptr;
    if (!number) return kIOReturnUnsupported;
    if (kauth_cred_getuid(kauth_cred_get()) || !TVKGPUClient::privileged(current_task(), false, false))
        return kIOReturnNotPrivileged;
    return replay(number->unsigned64BitValue());
}

// State 0 is power off. Only an announced sleep parks: macOS may lower a driver's state for other reasons.
IOReturn TVKGPU::setPowerState(unsigned long state, IOService *) {
    IOLockLock(lock);
    if (online && g->recover) {
        if (!state && going && !sleeping) {
            IOLog("TVKGPU: power going, parking\n");
            sleepNow();
        } else if (state && sleeping) {
            // `going` stays: this may be a dark wake, which ends without a new announcement. Only macOS saying that it
            // is awake, or will not sleep, clears it (2026-12-31: black screen after the second sleep).
            IOLog("TVKGPU: power back\n");
            sleeping = false;
            resume();
            IOLockWakeup(lock,g,false);
        }
    }
    IOLockUnlock(lock);
    return kIOPMAckImplied;
}

IOService *TVKGPU::probe(IOService *provider, SInt32 *score) {
    return bootLevel() ? IOService::probe(provider, score) : nullptr;
}

bool TVKGPU::start(IOService *provider) {
    level = bootLevel();
    if (!level || !IOService::start(provider)) return false;
    TVKGPU *expected = nullptr;
    if (!__atomic_compare_exchange_n(&arenaOwner, &expected, this, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        IOService::stop(provider);
        return false;
    }
    pci = OSDynamicCast(IOPCIDevice, provider);
    lock = IOLockAlloc();
    // The exclusive claim is a bonus. Apple's display code may already hold it, and
    // The earlier chip tests ran without one (2026-12-24). alone() is the real peer check.
    bool sole = lock && pci && alone();
    if (sole) opened = pci->open(this);
    if (sole) barRange = pci->getDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0);
    if (identity() && alone()) bar = mapping(barRange, level >= 2, 0x1000000);
    if (bar) g = static_cast<gpu *>(IOMalloc(sizeof(gpu)));
    gpu_io io = {static_cast<Apertures *>(this), readReg, writeReg, readMem, writeMem,
                 clearMem, clockNS, pauseUS, safe};
    if (g) {
        IOLockLock(lock);
        int mb = arg("tvkmb");
        if (mb && mb != 16 && mb != 32 && mb != 64 && mb != 96 && mb != 128 && mb != 184)
            IOLog("TVKGPU: unsupported tvkmb=%d, using 16 MiB\n", mb);
        arenaEnd = mb == 184 ? GPU_MAX_END : mb == 128 ? GPU_128_END : mb == 96 ? GPU_96_END : mb == 64 ? GPU_SHORT_END :
                   mb == 32 ? GPU_DIRECT_END : GPU_END;
        allowConsole = arg("tvkconsole") == 1;
        allowDirect = !allowConsole && level == 3 && arenaEnd >= GPU_DIRECT_END &&
                      arg("tvkdirect") == 1;
        allowDesktop = arg("tvkdesktop") == 1;
        if (allowDesktop) IOLog("TVKGPU: tvkdesktop=1, WindowServer (uid 88) may open type 0 clients\n");
        if (allowConsole) IOLog("TVKGPU: console applications can submit unrestricted GPU commands\n");
        bool ok = !gpu_init_limit(g, &io, level, arenaEnd);
        if (ok) g->prepare_submit = prepare;
        pressure = arg("tvkpressure") == 1;
        int recovery = 0;
        if (ok && level == 3 && PE_parse_boot_argn("tvkrecover", &recovery, sizeof recovery)) {
            g->recover = recovery == 1;
            if (recovery && !g->recover) IOLog("TVKGPU: invalid tvkrecover, disabled\n");
        }
        int sharing=arg("tvkshare");
        if (allowConsole || !allowDesktop || level!=3 || (sharing!=1 && sharing!=2)) sharing=0;
        if (sharing) {
            allowDirect=false;
            // tvkplayer=1: a third place, for our own players, so that one can play while a browser has the app's.
            g->share.owners=arg("tvkplayer")==1 ? 3 : 2;
            imageBytes=(arg("tvkmove")==1 ? 3u : 2u)*g->share.owners<<20;
            if (g->share.owners>GPU_PLAYER) IOLog("TVKGPU: tvkplayer=1, programs named tvk-metal-* have a place of their own\n");
            // tvkside=1: and their video channel stays on the chip beside the desktop's, so decoding and drawing run at
            // the same time. Off without it: one job at a time, as up to 1.3.61 (2027-01-02).
            g->share.side=g->share.owners>GPU_PLAYER && arg("tvkside")==1;
            if (g->share.side) IOLog("TVKGPU: tvkside=1, a player's video runs beside the desktop\n");
        }
        if (ok && g->recover) {
            vmImage = static_cast<uint32_t *>(IOMalloc(imageBytes));
            if (!vmImage) {
                g->recover = 0;
                IOLog("TVKGPU: no VM snapshot memory, recovery disabled\n");
            }
        }
        if (ok) {
            g->core.spill_images = arg("tvkspill") == 1;
            g->core.move_images = arg("tvkmove") == 1;
            if (g->core.move_images)
{
                int most = arg("tvkmoveout"); // MiB of normal memory for moved pictures
                g->core.move_limit = uint64_t(most > 0 && most <= 448 ? most : 384) << 20;
                IOLog("TVKGPU: tvkmove=1, movable pictures are born in the move window and may move to system memory\n");
            }
            g->log_refusal = logRefusal;
            g->log_arena = logArena;
            int mode = 1;
            if (PE_parse_boot_argn("tvkscatter", &mode, sizeof mode)) {
                if (mode >= 0 && mode <= 2) g->scatter_mode = mode;
                else IOLog("TVKGPU: ignoring invalid tvkscatter=%d\n", mode);
            }
        }
        int sys = arg("tvksys");
        if (ok && sys && level == 3) {
            auto probe = sys > 0 && sys <= 256 ? wire(io.ctx, TVK_PAGE_SIZE) : nullptr;
            if (probe && !unwire(probe)) {
                gpu_enable_system(g, sys, wire, unwire);
                g->move_copy = moveCopy;
                if (mb > 96 && sys > 128)
                    IOLog("TVKGPU: tvkmb=%d caps tvksys at 128 MiB for scatter VA\n", mb);
                // Root only: with console programs allowed there is no import at all.
                int import = arg("tvkimport");
                if ((import == 1 || import == 2) && !allowConsole) {
                    gpu_enable_import(g, wireUser);
                    desktopImport = import == 2 && allowDesktop;
                    IOLog("TVKGPU: import of caller memory enabled%s\n", desktopImport ? ", WindowServer included" : "");
                }
            } else {
                // 2026-12-30: rather fail loudly than run a desktop on less memory than asked for.
                IOLog("TVKGPU: ERROR, tvksys=%d refused. NOT STARTING without the memory asked for\n", sys);
                ok = false;
            }
        }
        // After a start with the lid closed the screen reads pictures in another order (0x8000), which nothing here
        // writes. No picture switching for this start (review 2027-01-02).
        const uint32_t layout = ok && arg("tvkflip") == 1 ? rd(g, 0x610b24) : 0x8003;
        if (layout != 0x8003) IOLog("TVKGPU: no picture switching, the screen reads pictures as %x and not 8003\n", layout);
        if (ok && level == 3 && allowDesktop && !allowConsole && arg("tvkflip") == 1 && layout == 0x8003 &&
            !gpu_show_enable(g)) {
            enabled = true;
            IOLog("TVKGPU: the chip copies finished pictures for the screen, %u places\n", g->show_slots);
        }
        if (ok && sharing && arg("tvkhold")>0) {
            const int ms=arg("tvkhold")<8 ? arg("tvkhold") : 8;
            nanoseconds_to_absolutetime(ms*1000000ull,&grace);
            nanoseconds_to_absolutetime(20000000,&longest);
            IOLog("TVKGPU: desktop first, an app waits %d ms after its last batch\n",ms);
        }
        if (ok && sharing) {
            if (gpu_share_enable(g,sharing)) {
                IOLog("TVKGPU: sharing needs wired DMA and full tables\n");
                ok=false;
            } else if (sharing==2 && !g->wire_user) gpu_enable_import(g,wireUser);
        }
        if (ok && arg("tvkboot") == 1 && arg("tvkscript") != 1) proof = consoleProof(pci, rd(g, 0x610b24));
        if (ok && arenaEnd != g->limit) {
            IOLog("TVKGPU: ERROR, tvkmb=%d needs the full tvksys table. NOT STARTING without the memory asked for\n", mb);
            ok = false;
        }
        IOLockUnlock(lock);
        if (ok) loop = IOWorkLoop::workLoop();
    }
    if (loop) timer = IOTimerEventSource::timerEventSource(this, tick);
    if (timer) armed = loop->addEventSource(timer) == kIOReturnSuccess;
    if (armed) {
        uint8_t info[] = {0xde, 0x10, 0xa0, 0x08, 0, 0, uint8_t(pci->getBusNumber()),
                          uint8_t(pci->getDeviceNumber()), uint8_t(pci->getFunctionNumber())};
        if (setProperty("TVKPCI", info, sizeof(info))) {
            online = true;
            power = registerPrioritySleepWakeInterest(interest, this, nullptr);
            if (power) {
                if (g->recover) {
                    auto match = serviceMatching("IODisplayWrangler");
                    if (match) displayMatch = addMatchingNotification(gIOFirstMatchNotification,
                        match,foundDisplay,this,nullptr);
                    if (!displayMatch) IOLog("TVKGPU: display power match failed\n");
                    static IOPMPowerState states[2] = {
                        { 1, 0, 0, 0, {} },
                        { 1, kIOPMPowerOn | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, {} },
                    };
                    PMinit();
                    pmStarted = true;
                    provider->joinPMtree(this);
                    powered = registerPowerDriver(this, states, 2) == 0;
                    wakeSwitch = arg("tvkwake") == 1;
                    if (wakeSwitch) {
                        // For the next step: ioreg -rn TVKGPU -k TVKVBIOS
                        auto image = biosImage ? biosImage : static_cast<uint32_t *>(IOMalloc(TVKWake::Bios));
                        biosImage = image;
                        IOLockLock(lock);
                        TVKWakeIo io{g};
                        TVKRelight::tell(io, TVKRelight::Free); // memory can outlive a restart
                        const unsigned got = image ? TVKWake::bios(io, image) : 0;
                        TVKWake::faulted(io, wakeSay, 0x700000);
                        IOLockUnlock(lock);
                        if (got) setProperty("TVKVBIOS", image, got);
                        IOLog("TVKGPU wake: on, video BIOS %u bytes\n", got);
                        biosSize = got;
                        if (got && powered) setProperty("TVKWakeReady", true); // TVKScreen allows sleep only then
                    }
                    if (powered) changePowerStateTo(1);
                }
                const int full = arg("tvkfull");
                if (level == 3 && (full == 1 || full == 3)) {
                    IOLockLock(lock);
                    // Allows the run-time request, writes nothing. Only for the state it was made for.
                    bool known = (rd(g,0x20064) & 7) == TVK_FULL_BACK;
                    if (known) heatLock = IOLockAlloc();
                    if (heatLock) heatLoop = IOWorkLoop::workLoop();
                    if (heatLoop) heatTimer = IOTimerEventSource::timerEventSource(this,monitor);
                    if (heatTimer) heatAttached = !heatLoop->addEventSource(heatTimer);
                    if (heatAttached) heatParked = sleeping || dark || !online;
                    always = heatAttached && full == 3;
                    const int low = arg("tvkidle");
                    idle = always && (low == 1 || low == 2) ? low : 0;
                    if (idle) IOLog("TVKGPU: tvkidle=%d, slower after 2 s without work\n", low);
                    IOLog("TVKGPU: tvkfull=%d, core divider request %s\n", full, heatAttached ? "allowed" : "unavailable");
                    IOLockUnlock(lock);
                }
                if (g->share.mode) setProperty("TVKShare",true);
                setProperty("TVKColourTable",true); // display.h lets the screen's colour table be on
                registerService();
                IOLog("TVKGPU: started, level %d, exclusive claim %d\n", int(level), opened);
                return true;
            }
            halt();
        }
    }
    // A failed start costs a restart, so say how far it got.
    IOLog("TVKGPU: start failed, level %d sole %d open %d range %d bar %d gpu %d boot0 0x%x loop %d timer %d power %d\n",
          int(level), sole, opened, barRange != nullptr, bar != nullptr, g != nullptr,
          g ? g->s.boot0 : 0, loop != nullptr, armed, power != nullptr);
    cleanup();
    IOService::stop(provider);
    return false;
}

void TVKGPU::cleanup() {
    if (displayMatch) displayMatch->remove();
    if (displayPower) displayPower->remove();
    if (power) power->remove();
    if (pmStarted) PMstop();
    pmStarted = false;
    if (biosImage) IOFree(biosImage, TVKWake::Bios);
    biosImage = nullptr;
    keepVideo(nullptr);
    biosSize = 0;
    powered = false;
    if (vmImage) IOFree(vmImage,imageBytes);
    if (heatAttached) {
        heatTimer->cancelTimeout();
        heatLoop->removeEventSource(heatTimer);
    }
    if (heatTimer) heatTimer->release();
    if (heatLoop) heatLoop->release();
    if (armed) {
        timer->cancelTimeout();
        loop->removeEventSource(timer);
    }
    if (timer) timer->release();
    if (loop) loop->release();
    if (pinned) return;
    if (arena) arena->release();
    if (front) front->release();
    if (bar) bar->release();
    if (opened) pci->close(this);
    if (!exposed) __atomic_store_n(&arenaOwner, static_cast<TVKGPU *>(nullptr), __ATOMIC_RELEASE);
}
void TVKGPU::stop(IOService *provider) {
    halt();
    cleanup();
    IOService::stop(provider);
}
void TVKGPU::free() {
    if (g) IOFree(g, sizeof(*g));
    if (heatLock) IOLockFree(heatLock);
    if (lock) IOLockFree(lock);
    IOService::free();
}

IOReturn TVKGPU::newUserClient(task_t task, void *security, UInt32 type, IOUserClient **out) {
    bool sharing=g && g->share.mode;
    bool app=sharing && kauth_cred_getuid(kauth_cred_get())!=88;
    if (!out || type > 1 || (type && (!allowDirect || sharing)) ||
        !(app ? TVKGPUClient::named(task) :
          TVKGPUClient::privileged(task, allowConsole && !type, allowDesktop && !type))) return kIOReturnNotPrivileged;
    TVKGPUClient *c = new TVKGPUClient;
    if (!c) return kIOReturnNoMemory;
    if (!c->initWithTask(task, security, type)) {
        c->release();
        return kIOReturnNoResources;
    }
    IOLockLock(lock);
    unsigned role=!app ? GPU_DESKTOP : sharing && g->share.owners>GPU_PLAYER && TVKGPUClient::ours() ? GPU_PLAYER : GPU_APP;
    int openedID=online && !isInactive() ? (sharing ? gpu_enroll(g,role) : gpu_open(g,&c->id)) : TVK_E_DEVICE;
    bool ok=!openedID;
    if (ok && sharing) { c->id=g->share.owner[role].id; c->app=app; c->role=role; }
    if (ok) {
        retain();
        c->dev = this;
        c->direct = type == 1;
        task_reference(task);
        c->owner = task;
    }
    IOLockUnlock(lock);
    bool attached = ok && c->attach(this);
    if (!attached || !c->start(this)) {
        if (attached) c->detach(this);
        c->release();
        if (!sharing || openedID!=TVK_E_BUSY) return kIOReturnNoResources;
        // Monterey gives the program kIOReturnUnsupported for every refusal (seen 2027-01-01). So say here whom
        // it concerns: that one may ask again, and a program that is not let in at all still knows at once.
        int32_t pid=proc_selfpid();
        setProperty("TVKBusyFor",&pid,sizeof pid);
        return kIOReturnBusy;
    }
    *out = c;
    return kIOReturnSuccess;
}

void TVKGPUClient::closeOnce() {
    if (!dev) return;
    IOLockLock(dev->lock);
    if (id && dev->online) dev->closeID(id);
    id = 0;
    IOLockUnlock(dev->lock);
}
IOReturn TVKGPUClient::clientClose() {
    closeOnce();
    if (!isInactive()) terminate();
    return kIOReturnSuccess;
}
IOReturn TVKGPUClient::clientDied() { return clientClose(); }
void TVKGPUClient::stop(IOService *provider) {
    closeOnce();
    IOUserClient::stop(provider);
}
void TVKGPUClient::free() {
    closeOnce();
    if (owner) task_deallocate(owner);
    if (dev) dev->release();
    IOUserClient::free();
}

// Called under the device lock. Drain before mutating operations so the
// device layer cannot reap a completed submission behind the shadow copies.
int TVKGPUClient::request(const tvk_hdr *q, size_t n, void *out, size_t m) {
    gpu *g = dev->g;
    if (g->share.mode) {
        if (app && (q->op==TVK_OP_FULL || q->op==TVK_OP_SHOW || q->op==TVK_OP_CYCLE ||
            (q->op==TVK_OP_IMPORT && g->share.mode!=2))) return TVK_E_PERM;
        dev->look();
        if (app && g->share.owner[role].failed) return TVK_E_DEVICE;
        // An inactive client's prior work was drained before the switch.
        if (q->op!=TVK_OP_WAIT && q->op!=TVK_OP_GET_INFO && q->op!=TVK_OP_SYSTEM && !dev->choose(id)) return TVK_E_DEVICE;
    }
    if (g->share.side && q->op == TVK_OP_WAIT && g->share.owner[role].live) dev->finishBeside(false);
    if (id == g->s.active && !g->s.lost) {
        if (q->op == TVK_OP_WAIT) dev->finish(false);
        if (q->op == TVK_OP_CHANNEL_CREATE || q->op == TVK_OP_CHANNEL_DESTROY) dev->finishBeside(true);
        if (q->op == TVK_OP_SUBMIT || q->op == TVK_OP_BUFFER_CREATE ||
            q->op == TVK_OP_BUFFER_CLOSE || q->op == TVK_OP_CHANNEL_CREATE ||
            q->op == TVK_OP_CHANNEL_DESTROY || q->op == TVK_OP_IMPORT) dev->finish(true);
    }
    if (q->op == TVK_OP_FULL) {
        if (!privileged(owner,false,false)) return TVK_E_PERM;
        if (n != sizeof(tvk_full_req) || n != q->size || q->reserved ||
            m != sizeof(tvk_full_reply)) return TVK_E_INVALID;
        if (q->magic != TVK_MAGIC || q->version != TVK_ABI_VERSION) return TVK_E_VERSION;
        auto ctl = reinterpret_cast<const tvk_full_req *>(q);
        if (ctl->reserved || ctl->action > TVK_FULL_STATE) return TVK_E_INVALID;
        return dev->controlFull(ctl->action,static_cast<tvk_full_reply *>(out));
    }
    if (q->op == TVK_OP_SHOW) {
        if (m || n != sizeof(tvk_show_req) || n != q->size || q->reserved) return TVK_E_INVALID;
        if (q->magic != TVK_MAGIC || q->version != TVK_ABI_VERSION) return TVK_E_VERSION;
        if (!dev->allowDesktop || direct || kauth_cred_getuid(kauth_cred_get()) != 88 ||
            !id || id != g->s.active) return TVK_E_PERM;
        return dev->publish(id, *reinterpret_cast<const tvk_show_req *>(q));
    }
    if (!app && id == g->s.active && g->show_slots && n == sizeof(tvk_handle_req) &&
        (q->op == TVK_OP_CHANNEL_DESTROY || q->op == TVK_OP_BUFFER_CLOSE)) {
        auto handle = reinterpret_cast<const tvk_handle_req *>(q)->handle;
        if (q->op == TVK_OP_BUFFER_CLOSE) {
            if (handle && dev->settleAll(handle)) return TVK_E_BUSY;
        } else dev->settleAll();
    }
    // A write outside DROP cannot continue to advertise a prior publication.
    // Validate bounds before inspecting hostile counts. Even a rejected
    // submission may conservatively retire a frame into its own backing.
    if (!app && g->show_slots && id == g->s.active && q->op == TVK_OP_SUBMIT &&
        n == sizeof(tvk_submit_req)) {
        auto submit = reinterpret_cast<const tvk_submit_req *>(q);
        if (submit->buffer_count > TVK_MAX_SUBMIT_BUFFERS) return TVK_E_INVALID;
        for (auto &p : dev->pictures) {
            if (p.state != Picture::Published) continue;
            for (unsigned i = 0; i < submit->buffer_count; ++i) {
                auto &b = submit->buffers[i];
                if ((b.access & TVK_ACCESS_WRITE) &&
                    (b.handle == p.request.handle || b.handle == p.request.host_handle)) {
                    if (dev->settle(p)) return TVK_E_BUSY;
                    break;
                }
            }
        }
    }
    static_assert(sizeof(gpu_status_heat) < sizeof(gpu_status_clocks) && sizeof(gpu_status_heat) != sizeof(gpu_status_ext),
                  "STATUS sizes tell the requests apart");
    if (q->op == TVK_OP_STATUS && (m == sizeof(gpu_status_ext) || m == sizeof(gpu_status_clocks) ||
                                   m == sizeof(gpu_status_heat))) {
        auto &snapshot = dev->metricsOf(role);
        int rc = gpu_request(g, id, q, n, &snapshot.base, sizeof(snapshot.base));
        if (rc) return rc;
        if (m == sizeof(gpu_status_clocks)) {
            if (g->shutdown || g->s.lost || !dev->identity()) return TVK_E_DEVICE;
            // gt215.c read_pll: normal and bypass sources use indices
            // 0..2 and 16..18. Both reference PLLs take the NVAF 471c path.
            static const uint32_t offsets[] = {
                0x4200,0x4204,0x4220,0x4224,0x4000,0x4004,0x471c,
                0xe820,0xe824,0xe8a0,0xe8a4,
                0x4120,0x4124,0x4128,0x4160,0x4164,0x4168
            };
            auto clocks = static_cast<gpu_status_clocks *>(out);
            static_assert(sizeof(offsets) == sizeof(clocks->reg), "clock snapshot ABI");
            for (unsigned i = 0; i < sizeof(offsets)/sizeof(*offsets); ++i) {
                clocks->reg[i] = offsets[i];
                clocks->value[i] = rd(g, offsets[i]);
            }
        }
        if (m == sizeof(gpu_status_heat)) {
            if (g->shutdown || g->s.lost || !dev->identity()) return TVK_E_DEVICE;
            static const uint32_t offsets[TVK_HEAT_REGS] = {
                0x20048,0x20060,0x20064,0x20074,0x2004c,0x20008,0x20000,0x20004,
                // temperature, critical threshold and hysteresis, threshold 2, then the GPIO lines
                // that could select a voltage (nouveau nv50_gpio). All as they are, nothing is set up.
                0x20400,0x20480,0x20484,0x204c0,0xe104,0xe108,0xe280,0xe284
            };
            auto heat = static_cast<gpu_status_heat *>(out);
            for (unsigned i = 0; i < TVK_HEAT_REGS; ++i) {
                heat->reg[i] = offsets[i];
                heat->value[i] = rd(g, offsets[i]);
            }
        }
        bcopy(&snapshot, out, sizeof(snapshot));
        return TVK_OK;
    }
    g->prefer_direct = direct;
    if (q->op == TVK_OP_IMPORT) {
        // Refuse here, before the chip is started and claimed for nothing.
        if (!(app ? g->share.mode==2 && named(owner) : privileged(owner, false, dev->desktopImport && !direct))) {
            bzero(out, m);
            dev->keepLost();
            return TVK_E_PERM;
        }
        dev->importTask = owner;
    }
    if (q->op == TVK_OP_SUBMIT) dev->working();
    const bool wasUp = g->s.up;
    int rc = g->share.mode && q->op!=TVK_OP_WAIT ? gpu_shared_request(g,id,q,n,out,m) :
             gpu_request(g, id, q, n, out, m);
    // The chip stops when its last client leaves, and that switches the video engines off. Only a wake loaded them
    // again, so after a logout video submits were refused until the next sleep (review 2027-01-01).
    if (!wasUp && g->s.up) dev->reloadVideo();
    // Include quota/handle refusals before gpu_alloc. Under the device lock,
    // count the same unavailable pages as find_run, excluding the full PT.
    if (rc && dev->pressure && q->op == TVK_OP_BUFFER_CREATE) {
        uint32_t used=0, run=0, largest=0, images=0;
        for (uint32_t a=GPU_USER+(g->core.system_limit?GPU_FULL_PT:0); a<g->limit; a+=TVK_PAGE_SIZE) {
            uint32_t i=(a-GPU_USER)/TVK_PAGE_SIZE;
            uint32_t j=(a-GPU_END)/TVK_PAGE_SIZE;
            if (g->pages[i] || (a>=GPU_END && a<GPU_DIRECT_END && (g->exposed[j/64]>>(j%64)&1))) {
                ++used;
                run=0;
            } else if (++run>largest) largest=run;
        }
        for (const auto &obj:g->objects) if (obj.used && obj.kind) ++images;
        (void)used; (void)images; // stand-in IOLog discards arguments
        IOLog("TVKGPU: create rc=%d arena_used_KiB=%u largest_free_KiB=%u tiled=%u\n",
              rc, used*4, largest*4, images);
        // A shorter request has no fields to print: they would be read past its end (review 2027-01-01).
        if (rc==TVK_E_QUOTA && g->share.refused && n==sizeof(tvk_buffer_create_req))
            IOLog("TVKGPU: app refused %llu KiB (domain %u kind %x), limit %u (1 objects 2 imports 3 its share 4 system), holds %u objects %u KiB\n",
                  ((const tvk_buffer_create_req *)q)->size>>10, ((const tvk_buffer_create_req *)q)->domain,
                  ((const tvk_buffer_create_req *)q)->kind, g->share.refused, g->share.held_objects, g->share.held_arena);
        if (g->core.move_images) {
            struct tvk_move_report r;
            tvk_move_report(&g->core, &r);
            (void)r;
            IOLog("TVKGPU: moves out %llu back %llu refused %llu. arena %u (fixed %u pinned %u unused %u new %u failed %u busy %u free %u) spilled %u moved %u, %llu KiB\n",
                  g->core.moves_out, g->core.moves_back, g->core.moves_refused, r.arena, r.fixed, r.pinned, r.unused, r.floor,
                  r.failed, r.busy, r.free, r.spilled, r.moved, r.moved_bytes >> 10);
        }
    }
    dev->importTask = nullptr;
    g->prefer_direct = 0;
    if (!rc && q->op == TVK_OP_SUBMIT && dev->timer->setTimeoutUS(TICK_US)) {
        dev->finish(true);
        if (g->s.lost) {
            bzero(out, m);
            rc = TVK_E_DEVICE;
        }
    }
    dev->keepLost();
    if (rc != TVK_E_BUSY || q->op != TVK_OP_WAIT || n != sizeof(tvk_wait_req)) return rc;
    auto wait = reinterpret_cast<const tvk_wait_req *>(q);
    if ((id != g->s.active && !g->share.owner[role].live) || !wait->timeout_ns || wait->timeout_ns > TVK_MAX_WAIT_NS || (wait->flags & TVK_WAIT_NOWAIT)) return rc;
    uint64_t delta;
    nanoseconds_to_absolutetime(wait->timeout_ns, &delta);
    uint64_t end = mach_absolute_time() + delta;
    while (rc == TVK_E_BUSY && mach_absolute_time() < end) {
        int result = IOLockSleepDeadline(dev->lock, g, end, THREAD_ABORTSAFE);
        if (!dev->available() || !id) return dev->parked && id ? TVK_E_BUSY : TVK_E_DEVICE;
        if (result != THREAD_AWAKENED) return TVK_E_BUSY;
        rc = gpu_request(g, id, q, n, out, m);
    }
    return rc;
}

// Selector 3: load the video engines' firmware (the three images back to back), or with no
// input turn them off. The images are code that runs on the GPU with access to memory, so
// only root may send them, and only on a Mac booted with tvkvideo=1.
IOReturn TVKGPUClient::video(IOExternalMethodArguments *a) {
    const size_t total = TVKGPU::VideoBytes;
    if (arg("tvkvideo") != 1 || kauth_cred_getuid(kauth_cred_get()) || !privileged(owner, false, false))
        return kIOReturnNotPrivileged;
    auto desc = a->structureInputDescriptor;
    if (a->asyncWakePort || a->scalarInputCount || a->structureInputSize || a->structureOutputSize ||
        a->structureOutputDescriptor || a->scalarOutputCount != 1 || !a->scalarOutput ||
        (desc && desc->getLength() != total))
        return kIOReturnBadArgument;
    uint32_t *images = nullptr;
    if (desc) {
        images = static_cast<uint32_t *>(IOMalloc(total));
        if (!images) return kIOReturnNoMemory;
        bool copied = desc->prepare(kIODirectionOut) == kIOReturnSuccess;
        if (copied) {
            copied = desc->readBytes(0, images, total) == total;
            if (desc->complete(kIODirectionOut) != kIOReturnSuccess) copied = false;
        }
        if (!copied) {
            IOFree(images, total);
            return kIOReturnBadArgument;
        }
    }
    IOReturn result = kIOReturnNotOpen;
    IOLockLock(dev->lock);
    if (dev->available() && id && !isInactive() && !dev->isInactive()) {
        int rc;
        dev->finishBeside(true);
        if (images) {
            rc = dev->startVideo(images);
        } else {
            rc = gpu_video_stop(dev->g);
            if (!rc) dev->keepVideo(nullptr); // switched off on purpose, so a wake leaves it off
        }
        IOLog("TVKGPU: video %s rc=%d\n", images ? "start" : "stop", rc);
        for (unsigned e = 0; images && e < 3; e++)
            IOLog("TVKGPU: video engine %u caps %08x limits %08x intr %08x fault %08x\n", e,
                  dev->g->video_seen[e][0], dev->g->video_seen[e][1], dev->g->video_seen[e][2], dev->g->video_seen[e][3]);
        if (images && !rc)
            IOLog("TVKGPU: video clock 41a4 %08x 471c %08x e820 %08x %08x e8a0 %08x %08x\n",
                  dev->g->video_clock[0], dev->g->video_clock[1], dev->g->video_clock[2], dev->g->video_clock[3],
                  dev->g->video_clock[4], dev->g->video_clock[5]);
        if (images && !rc) {
            dev->keepVideo(images);
            images = nullptr;
        }
        a->scalarOutput[0] = static_cast<uint64_t>(static_cast<int64_t>(rc));
        result = kIOReturnSuccess;
    } else if (dev->parked) result = kIOReturnBusy;
    IOLockUnlock(dev->lock);
    if (images) IOFree(images, total);
    return result;
}

IOReturn TVKGPUClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a,
                                   IOExternalMethodDispatch *, OSObject *, void *) {
    if (!dev || !admitted()) return kIOReturnNotPrivileged;
    if (a && selector == 3) return video(a);
    if (!a || selector > 2 || a->asyncWakePort || a->structureOutputDescriptor ||
        (a->scalarOutputCount && !a->scalarOutput)) return kIOReturnBadArgument;
    auto desc = a->structureInputDescriptor;
    size_t n = a->structureInputSize, m = a->structureOutputSize;
    IOReturn result = kIOReturnNotOpen;
    if (selector) {
        if (n || m || desc || a->scalarInputCount != 1 || !a->scalarInput ||
            a->scalarOutputCount != (selector == 1 ? 2u : 0u)) return kIOReturnBadArgument;
        uint64_t key = a->scalarInput[0];
        if (key > UINT32_MAX) return kIOReturnBadArgument;
        IOLockLock(dev->lock);
        const bool waited=app && !dev->apart(role) && dev->makeWay(id);
        if (dev->available() && id && !isInactive() && !dev->isInactive() && (!waited || admitted()) &&
            !(app && dev->g->share.owner[role].failed) && dev->choose(id))
            result = selector == 1 ? dev->addMap(id, key, owner, a->scalarOutput, direct)
                                   : dev->dropMap(id, key, true);
        else if (dev->parked) result = kIOReturnBusy;
        IOLockUnlock(dev->lock);
        return result;
    }
    if (a->scalarInputCount || a->scalarOutputCount != 1 || m > sizeof(gpu_status_clocks) ||
        (m && !a->structureOutput)) return kIOReturnBadArgument;
    if (desc) {
        if (n || desc->getLength() != sizeof(tvk_submit_req))
            return kIOReturnBadArgument;
        n = sizeof(tvk_submit_req);
    } else if (!a->structureInput || n < sizeof(tvk_hdr) || n > sizeof(tvk_channel_create_req))
        return kIOReturnBadArgument;

    auto q = static_cast<tvk_hdr *>(IOMalloc(n));
    if (!q) return kIOReturnNoMemory;
    bool copied = false;
    if (!desc) {
        bcopy(a->structureInput, q, n);
        copied = true;
    } else if (desc->prepare(kIODirectionOut) == kIOReturnSuccess) {
        copied = desc->readBytes(0, q, n) == n;
        if (desc->complete(kIODirectionOut) != kIOReturnSuccess) copied = false;
    }
    alignas(8) uint8_t reply[sizeof(gpu_status_clocks)] = {};
    if (!copied || (q->op == TVK_OP_SUBMIT) != bool(desc)) result = kIOReturnBadArgument;
    else {
        bool batch=dev->g->share.mode && desc && !dev->apart(role), waited=false;
        if (batch) __atomic_add_fetch(&dev->queued[app],1,__ATOMIC_SEQ_CST);
        IOLockLock(dev->lock);
        if (batch && !dev->grace) {
            // Yield to the desktop except once per eight contended desktop turns.
            // The rival is already on its way to the lock, so the wait is short. A signal must not
            // end it: an abortable sleep would return at once each time and spin.
            while (gpu_yield_turn(app,__atomic_load_n(&dev->queued[!app],__ATOMIC_SEQ_CST),
                                  dev->streak) && dev->online && id) {
                uint64_t delta;
                nanoseconds_to_absolutetime(1000000,&delta);
                waited=true;
                IOLockSleepDeadline(dev->lock,dev->g,mach_absolute_time()+delta,THREAD_UNINT);
            }
        }
        // With tvkhold the desktop never yields; the app's wait has its own limit.
        // A look, and a WAIT, take no turn away from anyone.
        if (app && !dev->apart(role) && q->op!=TVK_OP_WAIT && q->op!=TVK_OP_GET_INFO && q->op!=TVK_OP_SYSTEM)
            waited|=dev->makeWay(id);
        if (batch) {
            __atomic_sub_fetch(&dev->queued[app],1,__ATOMIC_SEQ_CST);
            dev->streak=app || !__atomic_load_n(&dev->queued[1],__ATOMIC_SEQ_CST) ? 0 : dev->streak+1;
            IOLockWakeup(dev->lock,dev->g,false);
        }
        if (dev->available() && id && !isInactive() && !dev->isInactive()) {
            // The user can log out while a batch waits for its turn.
            if (waited && !admitted()) result = kIOReturnNotPrivileged;
            else {
                a->scalarOutput[0] = request(q, n, m ? reply : nullptr, m);
                result = kIOReturnSuccess;
            }
        } else if (dev->parked) result = kIOReturnBusy;
        IOLockUnlock(dev->lock);
        if (!result && m) bcopy(reply, a->structureOutput, m);
    }
    IOFree(q, n);
    return result;
}
