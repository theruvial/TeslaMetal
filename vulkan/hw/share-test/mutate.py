"""Each mutant must compile and then fail a runtime check in its own copy."""
import shutil
from pathlib import Path
import tempfile
from test import root, run

dispatch='hw/share.inc'
mutants=[
 ('engines stay detached',dispatch,'g->first = 2;','/* missing */'),
 ('wrong subchannel','hw/submit.c','sub = 5, more','sub = 6, more'),
 ('copy without memory objects','hw/submit.c','more = copy, n = sizeof copy / 4','more = copy, n = 0'),
 ('no death reset',dispatch,'if (gpu_fifo_clean(g)) return TVK_E_DEVICE;', '/* missing */'),
 ('desktop exposed','hw/memory.c','!gpu_guest(g) && i < g->show_slots','i < g->show_slots'),
 ('media show pages','hw/memory.c','!gpu_guest(g) && i < g->show_slots','gpu_active_role(g)!=GPU_APP && i < g->show_slots'),
 ('early completion','hw/submit.c','if (rd(g, IB_GET) != g->s.put) return IB_GET;', '/* missing */'),
 ('bad fence loses desktop','hw/submit.c','if (!gpu_guest(g)) return gpu_fault(g,GPU_SEM);','return gpu_fault(g,GPU_SEM);'),
 ('no hang recovery','hw/submit.c','int hang=guest &&','int hang=0 &&'),
 ('shared ring','hw/channel.c','0x50, gpu_private(g,GPU_IB)','0x50, GPU_IB'),
 ('undercharge scatter',dispatch,'o->kind ? (o->size','0 ? (o->size'),
 ('lost context','hw/chip.c','if (g->restoring) return 0;', '/* reinitialize */'),
 ('missed invalidation',dispatch,'if (gpu_tlb(g)) return TVK_E_DEVICE;', '/* missing */'),
 ('wrong leaves','hw/memory.c','gpu_private(g, g->core.system_limit ? GPU_USER : GPU_PT)','GPU_USER'),
 ('dirty page','hw/memory.c','zero_mem(g, addr, (uint32_t)size);','/* missing */'),
 ('wrong generation',dispatch,'if (found<0) return TVK_E_NOENT;','if (found<0) found=APP;'),
 ('wrong RAMFC','hw/channel.c','gpu_private(g, FC) >> 8','FC >> 8'),
 ('missing reservation',dispatch,'i = (d->stride-(1u<<20))>>18','i = 5'),
 ('shared semaphore','hw/memory.c','gpu_private(g, GPU_SEM)','GPU_SEM'),
 ('object starvation',dispatch,'count >= (role==MEDIA ? MEDIA_OBJECTS :','count > (role==MEDIA ? MEDIA_OBJECTS :'),
 ('media object cap',dispatch,'role==MEDIA ? MEDIA_OBJECTS :','0 ? MEDIA_OBJECTS :'),
 ('media graphics channel',dispatch,'if (o[i].oclass!=TVK_CLASS_MSVLD','if (0 && o[i].oclass!=TVK_CLASS_MSVLD'),
 ('media imports',dispatch,'if (role==MEDIA && h->op==TVK_OP_IMPORT) return TVK_E_PERM;','/* missing */'),
 ('media takes the desktop fifth',dispatch,'uint64_t keep=g->core.config.vram_size/5;','uint64_t keep=0;'),
 ('pool keeps third bank',dispatch,'pool=g->limit-GPU_BASE-OWNERS*stride','pool=g->limit-GPU_BASE-2*stride'),
 ('depart keeps third bank',dispatch,'i<(OWNERS*d->stride-(1u<<20))>>18; ++i) g->occupied[i]=0','i<(2*d->stride-(1u<<20))>>18; ++i) g->occupied[i]=0'),
 ('priority inversion','include/tvk_hw.h','app ? streak<8 : streak>=8','app ? streak>=8 : streak<8'),
 ('import in mode one',dispatch,'d->mode != 2) return TVK_E_PERM;', 'd->mode == 0) return TVK_E_PERM;'),
 ('wake ignores later tables',dispatch,'i<OWNERS*d->stride/4','i<d->stride/4'),
 ('page faults stay fatal','hw/submit.c','if (g->s.reason == 0x100c90) {','if (0) {'),
 ('any channel is ours','hw/submit.c','return inst == gpu_private(g, GPU_INST) >> 12;','return inst != 1 + gpu_private(g, GPU_INST);'),
 ('any trap is memory','hw/submit.c','(trap & ~(uint32_t)MEMORY_TRAPS)','0'),
 ('page fault left unacknowledged','hw/chip.c','if (vm&0x80000000) wr(g,0x100c90,vm);','(void)vm;'),
 ('traps left standing','hw/chip.c','        trap_ack(g);','        (void)trap_ack;'),
 ('no reset limit','hw/submit.c','g->resets >= 3 &&','g->resets >= 3000 &&'),
 ('restart stops video politely','hw/chip.c','gpu_video_kill(g);','if (gpu_video_stop(g)) return -1;'),
 ('watchdog doubled','hw/submit.c','WATCHDOG_NS = 1000000000','WATCHDOG_NS = 2000000000'),
 ('quota subtraction wraps',dispatch,'(c->system_used>=app_system(g) ? 0 : app_system(g)-c->system_used)','app_system(g)-c->system_used'),
 ('desktop starves the guests',dispatch,'role==DESKTOP ? DESKTOP_OBJECTS : APP_OBJECTS','APP_OBJECTS+MEDIA_OBJECTS+DESKTOP_OBJECTS'),
 ('media charge wraps',dispatch,'q->size>UINT64_MAX-(GPU_CHUNK-1) ? UINT64_MAX :','0 ? UINT64_MAX :'),
]
run(root)
with tempfile.TemporaryDirectory() as tmp:
    v=Path(tmp)
    for folder in ('hw','include','core','raw','fake','backend'):
        shutil.copytree(root/folder,v/folder)
    for label,rel,old,new in mutants:
        path=v/rel
        original=path.read_bytes()
        assert old.encode() in original,label
        path.write_bytes(original.replace(old.encode(),new.encode(),1))
        try:
            run(v,mutant=True)
        finally:
            path.write_bytes(original)
        print('caught',label,flush=True)
