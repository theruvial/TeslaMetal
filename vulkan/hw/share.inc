/* Serialize two or three independent VMs through the measured CHID. The device lock
 * covers drain, eviction, invalidate and bind, including close and PM. */
enum { DESKTOP=GPU_DESKTOP, APP=GPU_APP, OWNERS=GPU_OWNERS,
       PLAYER=GPU_PLAYER, PLAYER_OBJECTS=128, PLAYER_ARENA=40u<<20, PLAYER_SYSTEM=32u<<20, PLAYER_LEAST=8u<<20,
       APP_OBJECTS=512, APP_IMPORTS=2 }; /* half of the objects stay the desktop's. It was a quarter for the app until Patina
                                           * was refused 4 KiB with 45 MiB free and aborted (2026-12-31) */
int gpu_share_enable(struct gpu *g,unsigned mode) {
    if ((mode!=1 && mode!=2) || g->share.mode || g->s.up || !g->core.system_limit) return TVK_E_INVALID;
    unsigned owners=g->share.owners ? g->share.owners : 2;
    if (owners<2 || owners>OWNERS) return TVK_E_INVALID;
    unsigned stride=(g->core.move_images?3u:2u)<<20;
    uint64_t pool=g->limit-GPU_BASE-owners*stride;
    struct tvk_config *k=&g->core.config;
    k->max_buffer_size=k->vram_size=k->gart_size=k->bar_size=k->vram_quota=k->gart_quota=pool;
    g->share.stride=stride;
    g->share.owners=owners;
    g->share.mode=mode;
    return TVK_OK;
}
/* Reserve two thirds for desktop allocations and half the wired window.
 * Count whole chunks for tiled fallback even before scatter is needed. */
static uint64_t app_third(struct gpu *g) { return (g->core.config.vram_size/3)&~65535ull; }
/* The app and the player share the half that is not the desktop's. A player gets a little even when the app has it all. */
static uint64_t app_system(struct gpu *g,unsigned role) {
    uint32_t other=g->share.owner[role==PLAYER ? APP : PLAYER].id;
    uint64_t half=g->core.system_limit/2, used=other ? g->clients[(other&0xffffu)-1].system_used : 0;
    half=used<half ? half-used : 0;
    if (role!=PLAYER) return half;
    uint64_t least=g->core.system_limit/16<PLAYER_LEAST ? g->core.system_limit/16 : PLAYER_LEAST;
    return half>PLAYER_SYSTEM ? PLAYER_SYSTEM : half<least ? least : half;
}
static uint64_t app_bytes(struct gpu *g,unsigned index) {
    uint64_t arena=0;
    for (unsigned i=0;i<g->core.object_count;i++) {
        struct tvk_object *o=&g->objects[i];
        if (o->used && o->client==index && !o->moved && !(o->flags & TVK_BUF_SYSTEM))
            arena += o->kind ? (o->size+GPU_CHUNK-1) & ~(uint64_t)(GPU_CHUNK-1) : o->size;
    }
    return arena;
}
/* A third is always the app's. Beyond that it may borrow what nobody uses, up
 * to two thirds, while a fifth of the arena stays free for the desktop, which
 * can also move its own pictures out. Firefox died in full screen video at
 * its third with 66 MiB unused (2026-12-31). A small arena is not lent. */
/* spare: how far into that fifth a small buffer may go. */
static uint64_t held(struct gpu *g,unsigned role) {
    uint32_t id=g->share.owner[role].id;
    return id ? app_bytes(g,(id&0xffffu)-1) : 0;
}
/* A player needs about 15 MiB for 720p and 30 for 1080p (counted in video/vp4.c, not measured). An app that borrowed
 * all it may leaves a fifth, so the player may use half of that fifth. The desktop can move its own pictures out. */
static uint64_t player_room(struct gpu *g) {
    uint64_t all=g->core.config.vram_size, left=gpu_arena_free(g), keep=all/10;
    uint64_t most=held(g,PLAYER)+(left>keep ? left-keep : 0), top=all/4<PLAYER_ARENA ? all/4 : PLAYER_ARENA;
    return (most<top ? most : top)&~65535ull;
}
static uint64_t app_room(struct gpu *g,unsigned role,uint64_t spare) {
    if (role==PLAYER) return player_room(g);
    uint64_t third=app_third(g), all=g->core.config.vram_size;
    if (all < 128ull<<20) return third;
    uint64_t left=gpu_arena_free(g), keep=all/5-spare;
    /* While a player is open, what it has not taken yet is not lent out. */
    if (g->share.owner[PLAYER].id && held(g,PLAYER)<PLAYER_ARENA) keep+=PLAYER_ARENA-held(g,PLAYER);
    uint64_t most=held(g,APP) + (left>keep ? left-keep : 0);
    return most<third ? third : most>2*third+spare ? 2*third+spare : most&~65535ull;
}
static uint64_t app_arena(struct gpu *g,unsigned role) { return app_room(g,role,0); }
int gpu_enroll(struct gpu *g, unsigned role) {
    struct gpu_dispatch *d=&g->share;
    if (!d->mode || role>=d->owners || g->shutdown || g->s.lost) return TVK_E_DEVICE;
    if (d->sleeping || d->owner[role].id) return TVK_E_BUSY;
    return gpu_open(g, &d->owner[role].id);
}

/* A channel that is on the chip stays there, with the job it may be running. */
static void put_aside(struct gpu *g) {
    struct gpu_owner *o=&g->share.owner[gpu_role(g)];
    o->submitted=g->s.submitted;
    o->completed=g->s.completed;
    if (!g->s.bound) return;
    o->live=1;
    o->chid=g->chid; o->put=g->s.put; o->fence=g->fence; o->first=g->first;
    o->pending=g->pending; o->deadline=g->deadline; o->looked=g->looked;
    o->ref=g->ref; o->rebind=g->rebind; o->count=g->binding_count;
    for (unsigned i=0;i<o->count;i++) o->objects[i]=g->bindings[i];
}
/* An owner whose channel is not on the chip has the turn without one. Its reference stays in its record. */
static void take_up(struct gpu *g, unsigned role) {
    struct gpu_dispatch *d=&g->share;
    struct gpu_owner *o=&d->owner[role];
    g->s.active=o->id;
    g->s.submitted=o->submitted;
    g->s.completed=o->completed;
    g->private_offset=role*d->stride;
    g->move_pt=g->core.move_images ? gpu_private(g,GPU_USER+GPU_FULL_PT) : 0;
    g->s.bound=o->live;
    g->pending=g->deadline=g->ref=0;
    g->rebind=g->chid=0;
    if (!o->live) return;
    g->chid=o->chid; g->s.put=o->put; g->fence=o->fence; g->first=o->first;
    g->pending=o->pending; g->deadline=o->deadline; g->looked=o->looked;
    g->ref=o->ref; g->rebind=o->rebind; g->binding_count=o->count;
    for (unsigned i=0;i<o->count;i++) g->bindings[i]=o->objects[i];
    o->live=0;
    o->pending=o->ref=0;
}
unsigned gpu_turn(struct gpu *g, unsigned role) {
    unsigned had=gpu_role(g);
    if (role!=had) { put_aside(g); take_up(g,role); }
    return had;
}
int gpu_drain_beside(struct gpu *g) {
    unsigned i=gpu_beside(g);
    if (i==OWNERS || !g->share.owner[i].pending) return 0;
    unsigned had=gpu_turn(g,i);
    int rc=gpu_drain(g);
    gpu_turn(g,had);
    return rc;
}

/* Preserve the channel reference until the RAMFC can be rebuilt. */
static int park(struct gpu *g, struct gpu_dispatch *d) {
    if (g->pending && gpu_sync(g)) return TVK_E_DEVICE;
    if (!g->s.active) return TVK_OK;
    struct gpu_owner *old=&d->owner[gpu_role(g)];
    old->submitted=g->s.submitted;
    old->completed=g->s.completed;
    if (g->s.bound) {
        /* Saved after the stop: that may wait for the channel beside this one, which goes through the same record. */
        const uint64_t ref = g->ref;
        if (!gpu_channel_stop(g, ref)) return TVK_E_DEVICE;
        old->rebind = g->rebind;
        old->ref = ref;
        old->count = g->binding_count;
        old->chid = 0;
        for (unsigned i = 0; i < old->count; i++) old->objects[i] = g->bindings[i];
    }
    return TVK_OK;
}

/* Make the channel whose reference the owner kept. */
static int bring_back(struct gpu *g, struct gpu_owner *o) {
    uint64_t cookie;
    g->restoring = 1;
    int rc = gpu_channel_create(g, o->id, o->ref, o->objects, o->count, &cookie);
    g->restoring = 0;
    if (rc) { gpu_fault(g, 0xd006); return TVK_E_DEVICE; }
    g->first = 2; /* attach the engines again */
    g->rebind = o->rebind;
    o->ref = 0;
    return TVK_OK;
}
int gpu_retire_beside(struct gpu *g) {
    struct gpu_dispatch *d=&g->share;
    unsigned i=gpu_beside(g);
    if (i==OWNERS) return TVK_OK;
    const int was=g->s.bound;
    unsigned had=gpu_turn(g,i);
    int rc=park(g,d);
    if (rc) return rc;
    take_up(g,had);
    /* A fault in the job that was waited for took this one's channel too. */
    return was && !g->s.bound && d->owner[had].ref ? bring_back(g,&d->owner[had]) : TVK_OK;
}

/* Locked power transition. Compare all control memory, including every
 * context and table, before allowing either client back on. */
int gpu_power(struct gpu *g, uint32_t *image, int wake) {
    struct gpu_dispatch *d=&g->share;
    if (!image || g->s.lost || wake != (int)d->sleeping) return TVK_E_DEVICE;
    if (!wake) {
        if (!g->s.up || gpu_retire_beside(g) || park(g,d) || stop(g)) return TVK_E_DEVICE;
        d->sleeping=1;
    } else if (g->io.safe(g->io.ctx) || gpu_preflight(g)) {
        return TVK_E_DEVICE;
    }
    for (unsigned i=0;i<d->owners*d->stride/4;i++) {
        uint32_t word=ld(g,GPU_BASE+4*i);
        if (!wake) image[i]=word;
        else if (image[i]!=word) {
            gpu_fault(g,0xd007);
            return TVK_E_DEVICE;
        }
    }
    if (wake) {
        if (gpu_up(g)) return TVK_E_DEVICE;
        g->s.up=1;
        d->sleeping=0;
    }
    return TVK_OK;
}

/* The caller has granted the turn under the device lock. */
int gpu_select(struct gpu *g, uint32_t id) {
    struct gpu_dispatch *d=&g->share;
    unsigned role = DESKTOP;
    while (role < PLAYER && d->owner[role].id != id) ++role;
    struct gpu_owner *next = &d->owner[role];
    if (d->sleeping) return TVK_E_BUSY;
    if (!id || next->id != id) return TVK_E_NOENT;
    if (g->shutdown || g->s.lost || gpu_look(g)) return TVK_E_DEVICE;
    if (g->s.active == id && (g->s.bound || !next->ref)) return TVK_OK;
    if (!g->s.up) {
        if (start(g, id)) return TVK_E_DEVICE;
        /* gpu_vm already reserved the first table via busy(). */
        for (unsigned i = (d->stride-(1u<<20))>>18; i < (d->owners*d->stride-(1u<<20))>>18; ++i) g->occupied[i] = UINT64_MAX;

    } else if (next->live) {
        gpu_turn(g,role);
        return TVK_OK;
    } else {
        /* Two that draw take turns. Only a player's video channel and one that draws are on the chip together. */
        unsigned other=gpu_beside(g);
        if (other<OWNERS && d->owner[other].chid!=2 && gpu_retire_beside(g)) return TVK_E_DEVICE;
        if (d->side && g->s.bound && (g->chid==2 || (role==PLAYER && !gpu_video_bound(g)))) put_aside(g);
        else if (park(g,d)) return TVK_E_DEVICE;
    }
    take_up(g,role);
    if (!next->initialized) {
        /* Leave the common runlist word intact in bank zero. */
        if (gpu_build_directory(g)) return TVK_E_DEVICE;
        next->initialized = 1;
    }
    if (gpu_tlb(g)) return TVK_E_DEVICE;
    return next->ref ? bring_back(g,next) : TVK_OK;
}

/* Charge live objects, including
 * closed handles still awaiting their last fence or CPU unmap. */
int gpu_shared_request(struct gpu *g, uint32_t id,
                            const void *in, size_t n, void *out, size_t m) {
    struct gpu_dispatch *d=&g->share;
    if (!in || ((uintptr_t)in&7) || n<sizeof(struct tvk_hdr)) return TVK_E_INVALID;
    if (out && m<=sizeof(struct gpu_status)) wipe(out,m);
    const struct tvk_hdr *h = in;
    /* The reason belongs to this request only. One left from an app's request was logged for the next program's
     * (review 2027-01-01). */
    d->refused = 0;
    /* A driver looks the device up on a connection it then closes. That
     * must not take the turn, or cost a FIFO reset at the close. */
    if (h->op==TVK_OP_GET_INFO || h->op==TVK_OP_SYSTEM) return gpu_request(g,id,in,n,out,m);
    int rc = gpu_select(g,id);
    if (rc) return rc;
    unsigned role=gpu_role(g);
    if (role) {
        if (d->owner[role].failed) return TVK_E_DEVICE;
        if (h->op==TVK_OP_SHOW || h->op==TVK_OP_CYCLE || h->op==TVK_OP_FULL) return TVK_E_PERM;
    }
    if (role && (h->op == TVK_OP_BUFFER_CREATE || h->op == TVK_OP_IMPORT)) {
        uint64_t system=app_system(g,role), room=app_arena(g,role);
        system=system>g->clients[(id&0xffffu)-1].system_used ? system-g->clients[(id&0xffffu)-1].system_used : 0;
        unsigned count = 0, imports = 0;
        unsigned index = (id & 0xffffu) - 1;
        uint64_t arena=app_bytes(g,index);
        for (unsigned i=0; i<g->core.object_count; ++i) {
            struct tvk_object *o=&g->objects[i];
            if (o->used && o->client==index) {
                ++count;
                if (o->flags & TVK_BUF_IMPORT) ++imports;
            }
        }
        d->held_objects = count;
        d->held_arena = (uint32_t)(arena>>10);
        if (count >= (role==PLAYER ? PLAYER_OBJECTS : APP_OBJECTS)) { d->refused = 1; return TVK_E_QUOTA; }
        if (h->op == TVK_OP_IMPORT && n == sizeof(struct tvk_import_req)) {
            const struct tvk_import_req *q=in;
            if (d->mode != 2) return TVK_E_PERM;
            if (imports >= APP_IMPORTS || q->size > system) { d->refused = 2; return TVK_E_QUOTA; }
        }
        if (h->op == TVK_OP_BUFFER_CREATE && n == sizeof(struct tvk_buffer_create_req)) {
            const struct tvk_buffer_create_req *q=in;
            uint64_t left = q->flags & TVK_BUF_SYSTEM ? system : room>arena ? room-arena : 0;
            if (q->kind) left &= ~(uint64_t)(GPU_CHUNK-1);
            /* The core can move this app's old pictures out, or put a new one
             * in system memory. alloc_cb and relocate_cb hold the same limits,
             * so let it try (2026-12-31: an app got 59 MiB and no more). */
            int movable = !(q->flags & TVK_BUF_SYSTEM) && q->size<=room &&
                          (g->core.move_images || (g->core.spill_images && q->kind));
            if (q->size > left && !movable) { d->refused = q->flags & TVK_BUF_SYSTEM ? 4 : 3; return TVK_E_QUOTA; }
        }
    }
    return gpu_request(g,id,in,n,out,m);
}

int gpu_depart(struct gpu *g, unsigned role) {
    struct gpu_dispatch *d=&g->share;
    if (role>=OWNERS) return TVK_E_INVALID;
    struct gpu_owner *o=&d->owner[role];
    if (!o->initialized) {
        int result=tvk_client_death(&g->core,o->id);
        if (!result) wipe(o,sizeof(*o));
        return result;
    }
    int rc=gpu_select(g,o->id);
    if (rc) return rc;
    if (g->pending && gpu_sync(g)) return TVK_E_DEVICE;
    if (gpu_retire_beside(g)) return TVK_E_DEVICE; /* the FIFO is reset below */
    if (tvk_client_death(&g->core,o->id) || g->s.lost || g->s.bound) return TVK_E_DEVICE;
    /* No address can be reused before the outer lock is released. Flush
     * FIFO state once at teardown, never during a normal owner change. */
    if (gpu_fifo_clean(g)) return TVK_E_DEVICE;
    wipe(o,sizeof(*o));
    g->s.active = g->private_offset = 0;
    for (unsigned i=0; i<OWNERS; i++)
        if (d->owner[i].initialized) return gpu_select(g,d->owner[i].id);
    for (unsigned i=(d->stride-(1u<<20))>>18; i<(d->owners*d->stride-(1u<<20))>>18; ++i) g->occupied[i]=0;
    return stop(g) ? TVK_E_DEVICE : TVK_OK;
}

/* A CPU unmap can release the last reference after the owner lost its turn.
 * Select by validated mapping generation before reap can edit any leaves. */
int gpu_finish_mapping(struct gpu *g, uint64_t ref) {
    struct gpu_dispatch *d=&g->share;
    uint32_t index=(uint32_t)ref-1;
    if (index>=g->core.object_count) return TVK_E_NOENT;
    struct tvk_object *o=&g->objects[index];
    if (!o->used || o->generation!=ref>>32) return TVK_E_NOENT;
    for (unsigned i=0;i<OWNERS;i++) {
        unsigned id=d->owner[i].id;
        if (!id || (id&0xffffu)!=o->client+1) continue;
        int rc=gpu_select(g,id);
        return rc ? rc : tvk_unmapped(&g->core,ref);
    }
    return TVK_E_NOENT;
}
