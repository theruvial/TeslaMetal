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
 ('desktop exposed','hw/memory.c','!gpu_app(g) && i < g->show_slots','i < g->show_slots'),
 ('early completion','hw/submit.c','if (rd(g, gpu_ib_get(g)) != g->s.put) return IB_GET;', '/* missing */'),
 ('bad fence loses desktop','hw/submit.c','if (!gpu_app(g)) return gpu_fault(g,GPU_SEM);','return gpu_fault(g,GPU_SEM);'),
 ('no hang recovery','hw/submit.c','(!hang && !recoverable(g))','((void)hang, !recoverable(g))'),
 ('a desktop without its fence is fatal','hw/submit.c','(!app && g->s.reason==GPU_SEM)','0'),
 ('shared ring','hw/channel.c','0x50, gpu_private(g,GPU_IB)','0x50, GPU_IB'),
 ('undercharge scatter',dispatch,'o->kind ? (o->size','0 ? (o->size'),
 ('lost context','hw/chip.c','if (g->restoring) return 0;', '/* reinitialize */'),
 ('missed invalidation',dispatch,'if (gpu_tlb(g)) return TVK_E_DEVICE;', '/* missing */'),
 ('wrong leaves','hw/memory.c','gpu_private(g, g->core.system_limit ? GPU_USER : GPU_PT)','GPU_USER'),
 ('dirty page','hw/memory.c','zero_mem(g, addr, (uint32_t)size);','/* missing */'),
 ('wrong generation',dispatch,'!id || next->id != id','!id'),
 ('wrong RAMFC','hw/channel.c','gpu_private(g, FC) >> 8','FC >> 8'),
 ('missing reservation',dispatch,'i = (d->stride-(1u<<20))>>18','i = 5'),
 ('shared semaphore','hw/memory.c','gpu_private(g, GPU_SEM)','GPU_SEM'),
 ('object starvation',dispatch,'if (count >= (role==PLAYER','if (count > (role==PLAYER'),
 ('priority inversion','include/tvk_hw.h','app ? streak<8 : streak>=8','app ? streak>=8 : streak<8'),
 ('import in mode one',dispatch,'d->mode != 2) return TVK_E_PERM;', 'd->mode == 0) return TVK_E_PERM;'),
 ('wake ignores second table',dispatch,'i<d->owners*d->stride/4','i<d->stride/4'),
 ('page faults stay fatal','hw/submit.c','if (g->s.reason == 0x100c90) {\n        /* The record must','if (0) {\n        /* The record must'),
 ('any channel is ours','hw/submit.c','return inst == gpu_private(g, GPU_INST) >> 12;','return inst != 1 + gpu_private(g, GPU_INST);'),
 ('any trap is memory','hw/submit.c','(trap & ~(uint32_t)MEMORY_TRAPS)','0'),
 ('page fault left unacknowledged','hw/chip.c','if (vm&0x80000000) wr(g,0x100c90,vm);','(void)vm;'),
 ('traps left standing','hw/chip.c','        trap_ack(g);','        (void)trap_ack;'),
 ('a failed player blames the app','hw/submit.c','if (app) g->share.owner[gpu_role(g)].failed=1;','if (app) g->share.owner[GPU_APP].failed=1;'),
 ('wake ignores the third table',dispatch,'i<d->owners*d->stride/4','i<2*d->stride/4'),
 ('the third table is lent out',dispatch,'i < (d->owners*d->stride-(1u<<20))>>18','i < (2*d->stride-(1u<<20))>>18'),
 ('a player without the switch',dispatch,'role>=d->owners','role>=OWNERS'),
 ('a player hoards objects',dispatch,'PLAYER_OBJECTS=128','PLAYER_OBJECTS=512'),
 ('no reset limit','hw/submit.c','(!hang && !recoverable(g)) ||\n            (g->resets >= 3 &&','(!hang && !recoverable(g)) ||\n            (g->resets >= 3000 &&'),
 ('watchdog doubled','hw/submit.c','WATCHDOG_NS = 1000000000','WATCHDOG_NS = 2000000000'),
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
