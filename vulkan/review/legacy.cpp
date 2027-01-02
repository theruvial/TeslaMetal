// Simulate a channel that copies one uploaded row to a different mapped page.
// Use the original shadow handling, including full externalMethod dispatch.
#define TVK_OFFLINE
#include "TVKGPU.cpp"

int gpu_preflight(gpu*) { return 0; }
int gpu_vm(gpu*) { return 0; }
int gpu_up(gpu*) { return 0; }
int gpu_down(gpu*) { return 0; }
int gpu_fault(gpu *g, uint32_t) { g->s.lost = 1; return -1; }
static unsigned used;
int gpu_alloc(void*,uint32_t,uint64_t bytes,uint32_t,uint32_t,uint32_t,uint32_t,
              uint64_t *cookie,uint64_t *va) {
    if (bytes != 4096 || used >= 2) return -1;
    *cookie = *va = GPU_USER + 4096 * used++;
    return 0;
}
#ifdef TVK_OP_IMPORT
int gpu_import(void*,uint32_t,uint64_t,uint64_t,uint64_t*,uint64_t*) { return -1; }
#endif
void gpu_release(void*,uint64_t) { --used; }
int gpu_relocate(void*,uint32_t,uint64_t,int,uint64_t*,uint64_t*) { return -1; } // nothing moves here
int gpu_show(gpu*,uint64_t,uint32_t,uint32_t) { return -1; }
int gpu_restart(gpu*,uint64_t) { return -1; } // recovery is off here
int gpu_video_start(gpu*,const gpu_video_fw[3]) { return -1; } // no video engines here
// Sharing is off here too, so nothing asks for these.
int gpu_tlb(gpu*) { return -1; }
int gpu_build_directory(gpu*) { return -1; }
uint64_t gpu_arena_free(const gpu*) { return 0; }
int gpu_fifo_clean(gpu*) { return -1; }
int gpu_show_enable(gpu*) { return -1; }
int gpu_channel_create(void *ctx,uint32_t,uint64_t ref,const tvk_engine_object*,uint32_t n,uint64_t *cookie) {
    if (n != 4) return -1;
    *cookie = static_cast<gpu*>(ctx)->ref = ref;
    return 0;
}
int gpu_channel_stop(void*,uint64_t) { return 1; }
int gpu_submit(void *ctx,uint64_t,uint64_t seq,const tvk_resolved_buffer *bo,uint32_t n,
               const tvk_resolved_push *p,uint32_t count) {
    if (n != 2 || count != 1 || p->length != 2560 || p->gpu_va != GPU_USER ||
        bo[1].cookie != GPU_USER + 4096 || !(bo[1].access & TVK_ACCESS_WRITE)) return -1;
    static_cast<gpu*>(ctx)->pending = seq;
    return 0;
}
int gpu_sync(gpu *g) {
    auto row = arenaWords + (GPU_USER - GPU_BASE) / 4;
    memcpy(row + 1024, row, 2560);
    auto seq = g->pending;
    g->pending = 0;
    return tvk_completed(&g->core, g->ref, seq);
}
int gpu_poll(gpu *g) { return gpu_sync(g); }
int gpu_drain(gpu*) { return 0; }
int gpu_look(gpu*) { return 0; } // one channel here
int gpu_trouble(gpu*) { return 0; }

#define EXPORT extern "C" __declspec(dllexport)
static IOUserClient *client;
static IOPCIDevice *pci;
static TVKGPU *service;
EXPORT int start_trial() {
    // Scanout fixture from the original kext/checks.cpp.
    boot = 3;
    regs[0] = 0x0af000a2;
    regs[0x100e10/4] = GPU_PHYS >> 12;
    regs[0x100e14/4] = 0x10000;
    regs[0x610010/4] = 1;
    regs[0x610a3c/4] = regs[0x610a38/4] = 0x636f7265;
    regs[0x610acc/4] = regs[0x610ac8/4] = 0xcf00;
    regs[0x610b1c/4] = regs[0x610b18/4] = 0x03200500;
    regs[0x610b24/4] = regs[0x610b20/4] = 0x8003;
    regs[0x610a88/4] = regs[0x610a84/4] = 0x100;
    pci = new IOPCIDevice;
    service = new TVKGPU;
    return !service->probe(pci, nullptr) || !service->start(pci) ||
           service->newUserClient(task, nullptr, 0, &client);
}
EXPORT int IOConnectCallMethod(uint32_t port, uint32_t sel, const uint64_t *in, uint32_t n,
                               const void *req, size_t len, uint64_t *out, uint32_t *m,
                               void *response, size_t *size) {
    if (port != 42) return -1;
    IOExternalMethodArguments a = {};
    Descriptor desc = {const_cast<void*>(req), len};
    if (len > 4096) a.structureInputDescriptor = &desc;
    else { a.structureInput = desc.p; a.structureInputSize = len; }
    a.scalarInput = const_cast<uint64_t*>(in);
    a.scalarInputCount = n;
    a.scalarOutput = out;
    a.scalarOutputCount = m ? *m : 0;
    a.structureOutput = response;
    a.structureOutputSize = size ? *size : 0;
    return client->externalMethod(sel, &a, nullptr, nullptr, nullptr);
}
EXPORT int finish_trial() {
    if (client->clientClose()) return -1;
    client->release();
    service->stop(pci);
    service->release();
    pci->release();
    return used || tasks || opens || allocated || unmaps != 19;
}
