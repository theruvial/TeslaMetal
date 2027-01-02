// SPDX-License-Identifier: MIT
// A pipe call may precede the user fence. Never block the producer on that
// call. Busy tells the pipe to drop its lock, then retry the same transaction.
// GPU synchronization here is bounded polling by this thread under the
// existing device lock. No completion thread or interrupt needs to run.

static bool layoutOK(const tvk_object *o, const tvk_show_req &q) {
    if (!o || o->domain != TVK_DOMAIN_VRAM || o->kind != 0x70 || o->flags ||
        o->gpu_va != o->cookie || q.width != 1280 || q.height != 800 || q.pitch != 5120 ||
        (q.tile_mode != 0x30 && q.tile_mode != 0x40) || (q.offset & 4095) ||
        (q.stride && q.stride != 5120 && q.stride != 8192)) return false;
    const uint64_t bytes = 5120u * (q.tile_mode == 0x30 ? 800u : 832u);
    return q.offset <= o->size && bytes <= o->size - q.offset;
}

// Compare the entire destination to the pipe's retained descriptor. Mapping
// the already wired *import* restricts any CPU fallback to the client's own
// pages. A display ID, descriptor length or first-page match alone is unsafe.
static IOMemoryMap *hostMapping(gpu *g, const Picture &p, const tvk_show_req &q) {
    auto o = tvk_resolve_idle(&g->core, g->s.active, q.host_handle);
    uint32_t bytes = q.stride * 800;
    if (!o || !bytes || q.stride != p.stride || o->flags != (TVK_BUF_SYSTEM | TVK_BUF_IMPORT) ||
        o->kind || o->size < bytes || p.identity->getLength() < bytes) return nullptr;
    auto s = g->system;
    while (s && s->va != o->gpu_va) s = s->next;
    if (!s || !s->imported || s->size != o->size) return nullptr;
    auto w = static_cast<Wired *>(s);
    if (!w->prepared || !w->attached || !w->buffer || !w->dma) return nullptr;
    // macOS stops the machine when the pages of a descriptor that isn't wired are asked for (test Mac, 2026-12-30 11:52).
    if (p.identity->prepare(kIODirectionInOut) != kIOReturnSuccess) return nullptr;
    bool same = true;
    for (unsigned a = 0; same && a < bytes; a += TVK_PAGE_SIZE) {
        IOByteCount n = 0;
        same = p.identity->getPhysicalSegment(a, &n, kIOMemoryMapperNone) == w->dma[a / TVK_PAGE_SIZE] &&
            n >= TVK_PAGE_SIZE;
    }
    if (p.identity->complete(kIODirectionInOut) != kIOReturnSuccess || !same) return nullptr;
    auto m = w->buffer->createMappingInTask(kernel_task, 0, kIOMapAnywhere);
    if (m && (!m->getVirtualAddress() || m->getLength() < bytes)) {
        m->release();
        return nullptr;
    }
    return m;
}

int TVKGPU::settle(Picture &p, bool discard) {
    auto &q = p.request;
    if (!discard && p.state == Picture::Pending) return TVK_E_BUSY;
    if (!discard && p.state == Picture::Poisoned) return TVK_E_DEVICE;
    if (p.host) {
        if (!discard) {
            auto o = tvk_resolve_idle(&g->core, g->s.active, q.handle);
            if (g->pending || g->s.lost || !arena || !layoutOK(o,q) || o->last_write[0] != p.write ||
                o->gpu_va < GPU_USER || o->gpu_va >= g->limit ||
                o->size > g->limit - o->gpu_va) return TVK_E_DEVICE;
            // The order of pixels was measured on the test Mac on 2026-12-30: x and y
            // take turns in the lowest address bits. Copy only visible BGRA
            // pixels. Exclude padded rows at tile height 64 and preserve host
            // stride padding.
            uint32_t lines = 4u << (q.tile_mode >> 4);
            auto dst = words(p.host);
            for (uint32_t y = 0; y < 800; ++y) {
                uint32_t a = uint32_t(o->gpu_va + q.offset) +
                    (y / lines) * lines * 5120;
                const uint32_t in = (y & 1) << 1 | (y & 2) << 2 | ((y % lines) & ~3u) << 4;
                for (unsigned x = 0; x < 1280; x += 16, a += 64 * lines)
                    for (unsigned i = 0; i < 16; ++i)
                        dst[y * (q.stride / 4) + x + i] =
                            ld(g, a + 4 * (in | (i & 1) | (i & 2) << 1 | (i & 12) << 2));
            }
            __sync_synchronize();
        }
        p.host->release();
        p.host = nullptr;
    }
    p.state = Picture::Empty;
    return TVK_OK;
}

int TVKGPU::settleAll(uint32_t handle) {
    int result = TVK_OK;
    for (auto &p : pictures) {
        if (handle && (p.state == Picture::Poisoned ||
            (p.request.handle != handle && p.request.host_handle != handle))) continue;
        int rc = settle(p);
        if (rc && result != TVK_E_DEVICE) result = rc;
    }
    return result;
}

void TVKGPU::releasePictures() {
    if (!g->show_slots) return;
    for (auto &p : pictures) {
        // The client can die between DROP and its first submit. The old
        // obligation survives until a replacement PUBLISH. Settle verifies
        // that those exact bytes have not since been written.
        if (p.state == Picture::Pending && p.host) p.state = Picture::Published;
        if (online && settle(p)) {
            // An incomplete generation cannot be presented as a success.
            // Preserve the tombstone until a new producer replaces it.
            settle(p,true);
            p.state = Picture::Poisoned;
        } else {
            if (!online) {
                if (settle(p)) IOLog("TVKGPU: unresolved display generation on shutdown\n");
                settle(p,true);
            }
            if (p.identity) p.identity->release();
            p = {};
        }
    }
    latest = 0;
}

int TVKGPU::publish(uint32_t id, const tvk_show_req &q) {
    bool ack = q.action == TVK_SHOW_READY || q.action == TVK_SHOW_ABORT;
    if (!ack && (!enabled || g->s.lost || !g->s.bound || dark || parked || sleeping))
        return TVK_E_DEVICE;
    if (q.action != TVK_SHOW_PUBLISH && (q.offset || q.seed || q.handle || q.width ||
        q.height || q.pitch || q.tile_mode || q.host_handle || q.stride)) return TVK_E_INVALID;
    if (q.action == TVK_SHOW_QUERY) return q.surface || q.generation ? TVK_E_INVALID : TVK_OK;
    if (!q.surface || !q.generation) return TVK_E_INVALID;
    for (auto &p : pictures) if (p.surface == q.surface) {
        if (q.action == TVK_SHOW_DROP) {
            if (q.generation <= latest || p.state == Picture::Pending) return TVK_E_BUSY;
            // Preserve the last good mapping for death before submit.
            // Once a writer touches it, its old sequence cannot pass settle.
            p.before = g->s.submitted;
            p.resets = gpu_owner_resets(g,GPU_DESKTOP);
            p.state = Picture::Pending;
            if (!p.host) p.request = q;
            else p.request.generation = q.generation;
            latest = q.generation;
            return TVK_OK;
        }
        if (p.request.generation != q.generation)
            return ack && p.state == Picture::Empty && q.generation <= latest ? TVK_OK : TVK_E_NOENT;
        if (ack) {
            settle(p,true);
            if (q.action == TVK_SHOW_ABORT) p.state = Picture::Poisoned;
            return TVK_OK;
        }
        if (q.action != TVK_SHOW_PUBLISH || p.state != Picture::Pending) return TVK_E_INVALID;
        if (g->pending || gpu_owner_resets(g,GPU_DESKTOP) != p.resets) return TVK_E_BUSY;
        auto o = tvk_resolve_idle(&g->core, id, q.handle);
        if (!layoutOK(o,q) || o->last_write[0] <= p.before) return TVK_E_INVALID;
        IOMemoryMap *next = nullptr;
        if (q.host_handle) {
            // CPU recovery needs the original linear aperture. A scattered
            // allocation may still be presented after an eager layer store.
            if (o->gpu_va < GPU_USER || o->gpu_va >= g->limit ||
                o->size > g->limit - o->gpu_va || !(next = hostMapping(g,p,q)))
                return TVK_E_PERM;
        }
        if (p.host) p.host->release();
        p.host = next;
        p.write = o->last_write[0];
        p.request = q;
        p.state = Picture::Published;
        return TVK_OK;
    }
    // A prior CPU fallback can retire an entry before its quiet-store ACK.
    return ack && q.generation <= latest ? TVK_OK : TVK_E_NOENT;
}

IOReturn TVKGPU::present(TVKPresent &r) {
    if (!online || sleeping || parked || dark) return kIOReturnBusy;
    if (r.action != TVK_PRESENT_SHOW && r.action != TVK_PRESENT_CLOSE && r.action != TVK_PRESENT_CPU)
        return kIOReturnBadArgument;
    if (!g->show_slots) return r.action == TVK_PRESENT_SHOW ? kIOReturnUnsupported : kIOReturnSuccess;
    look(); // as a request does: with tvkside=1 a player's fault may be waiting, and the copy would trip over it
    // Without a desktop its pictures are settled already. A switch that failed leaves
    // stores unsettled, so it must not read as "draw it yourself".
    if (g->share.mode && g->share.owner[GPU_DESKTOP].id && !choose(g->share.owner[GPU_DESKTOP].id))
        return kIOReturnError;
    finish(true);
    if (g->pending) return kIOReturnError;
    Picture *match = nullptr;
    for (auto &p : pictures) if (r.surface && p.surface == r.surface) match = &p;
    bool show = r.action == TVK_PRESENT_SHOW;
    int rc = TVK_OK;
    if (show && enabled && !g->s.lost && r.identity && r.surface &&
        (r.stride == 5120 || r.stride == 8192)) {
        auto mem = static_cast<IOMemoryDescriptor *>(r.identity);
        if (match && (match->identity != mem || match->stride != r.stride)) {
            // A settle that can never work must not read as busy, or the pipe tries again for good (review 2027-01-01).
            if (int old = settle(*match)) return old == TVK_E_BUSY ? kIOReturnBusy : kIOReturnError;
            match->identity->release();
            *match = {};
            match = nullptr;
        }
        if (!match && mem->getLength() >= 800u * r.stride) {
            for (unsigned i = 0; i < 16; ++i) {
                auto &p = pictures[replace++ % 16];
                if (p.state != Picture::Empty) continue;
                if (p.identity) p.identity->release();
                mem->retain();
                p = {};
                p.identity = mem;
                p.stride = r.stride;
                p.surface = r.surface;
                match = &p;
                break;
            }
        }
        if (match && match->state == Picture::Published && match->resets == gpu_owner_resets(g,GPU_DESKTOP) &&
            g->s.bound && identity() && scanout::boundsOK(g)) {
            auto &q = match->request;
            auto o = tvk_resolve_idle(&g->core,g->s.active,q.handle);
            // No kernel seed getter on this target. A nonzero observation
            // from the pipe is strict. READY revokes layer-observed changes.
            if (r.seed && r.seed != q.seed) settle(*match,true);
            else if (layoutOK(o,q) && o->last_write[0] == match->write) {
                const unsigned before = g->resets;
                if (!gpu_show(g, o->gpu_va + q.offset, q.tile_mode, r.slot)) return kIOReturnSuccess;
                if (before != g->resets) {
                    // The jobs the reset ended have failed, so there is nothing of theirs to merge.
                    IOLog("TVKGPU: reset %u during a screen copy, reason %x\n", g->resets, g->s.reason);
                    IOLockWakeup(lock, g, false);
                }
                keepLost();
                if (g->s.lost) return kIOReturnError;
            }
        }
    }
    if ((show || r.action == TVK_PRESENT_CPU) && r.surface) {
        if (match) rc = settle(*match);
    } else rc = settleAll();
    if (rc == TVK_E_BUSY) return kIOReturnBusy;
    if (rc) return kIOReturnError;
    return show ? kIOReturnUnsupported : kIOReturnSuccess;
}

IOReturn TVKGPU::callPlatformFunction(const OSSymbol *name, bool wait, void *a, void *b, void *c, void *d) {
    if (!name || !name->isEqualTo("TVKPresentV1"))
        return IOService::callPlatformFunction(name,wait,a,b,c,d);
    auto r = static_cast<TVKPresent *>(a);
    if (!r || r->size != sizeof(*r) || b || c || d || !lock) return kIOReturnBadArgument;
    IOLockLock(lock);
    IOReturn rc = present(*r);
    IOLockUnlock(lock);
    return rc;
}
