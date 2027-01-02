"""Each safeguard for two channels at once, taken out again, must fail a check in test.c (2027-01-02)."""
import os, shutil, subprocess, sys, tempfile
from pathlib import Path
v = Path(__file__).resolve().parents[2]
mutants = [
 ('the switch does nothing', 'hw/share.inc', 'if (d->side && g->s.bound && (', 'if (0 && g->s.bound && ('),
 ('beside each other without the switch', 'hw/channel.c', 'chid = g->share.side && video', 'chid = video'),
 ('a drawing player beside the desktop', 'hw/channel.c', 'g->share.side && video && gpu_role(g) == GPU_PLAYER', 'g->share.side && gpu_role(g) == GPU_PLAYER'),
 ('GR taken from the desktop for a video channel', 'hw/channel.c', 'if (g->chid != 2) { /* number 2 never had GR', 'if (1) { /* number 2 never had GR'),
 ('a dead channel stays on the run list', 'hw/channel.c', 'const uint32_t count = mine + !!beside;', 'const uint32_t count = 1 + !!beside;'),
 ('two video channels at once', 'hw/channel.c', 'o->chid == chid || (video', 'o->chid == chid || (0 && video'),
 ("GR flushed for the player's tables", 'hw/memory.c', 'if (no_gr) goto video;', 'if (0 && no_gr) goto video;'),
 ("video units flushed for the desktop's tables", 'hw/memory.c', ' && beside != 2 &&', ' &&'),
 ('the saved name is wiped by a wait', 'hw/share.inc', 'const uint64_t ref = g->ref;\n        if (!gpu_channel_stop(g, ref)) return TVK_E_DEVICE;\n        old->rebind = g->rebind;\n        old->ref = ref;',
  'old->ref = g->ref;\n        if (!gpu_channel_stop(g, old->ref)) return TVK_E_DEVICE;\n        old->rebind = g->rebind;'),
 ('sleep forgets the player', 'hw/share.inc', 'gpu_retire_beside(g) || park(g,d) || stop(g)', 'park(g,d) || stop(g)'),
 ('quitting forgets the other', 'hw/share.inc', '    if (gpu_retire_beside(g)) return TVK_E_DEVICE; /* the FIFO', '    /* the FIFO'),
 ("a hang is the desktop's", 'hw/submit.c', 'if (!held) held = why != GPU_SEM && (g->chid == 2 ? g->pending : o->pending) ? 2 : g->chid;\n    return held == o->chid && o->pending;', 'return held && o->chid == 9;'),
 ("a hang is the player's", 'hw/submit.c', 'return held == o->chid && o->pending;', 'return o->chid == 2 && o->pending;'),
 ("the desktop's hang is final", 'hw/submit.c', '(!g->pending && guilty != GPU_DESKTOP) ||\n        (!hung(g->s.reason) &&', '!g->pending ||\n        ((guilty == GPU_DESKTOP || !hung(g->s.reason)) &&'),
 ("the desktop's copy is final", 'hw/submit.c', '(!g->pending && guilty != GPU_DESKTOP) ||', '!g->pending ||'),
 ('a missing marker is final', 'hw/submit.c', "(!hung(g->s.reason) && g->s.reason != GPU_SEM && !recoverable(g))", '(!hung(g->s.reason) && !recoverable(g))'),
 ('a fault is whose turn it is', 'hw/submit.c', 'return inst == (GPU_INST + other * g->share.stride) >> 12;', 'return (void)inst, 0;'),
 ('the lost job is never reported', 'hw/submit.c', '    if (lost) {\n', '    if (0 && lost) {\n'),
 ('an idle desktop is not told', 'hw/submit.c', '} else g->rebind = 1; /* no job', '} else g->rebind = 0; /* no job'),
 ("the queue's position is anybody's", 'hw/submit.c', "(rd(g, 0x3204) & 0x7f) == (g->chid == 2 ? 2u : 1u)", '1'),
 ('no limit to resets', 'hw/submit.c', '!recoverable(g)) ||\n        (g->resets >= 3 &&', '!recoverable(g)) ||\n        (g->resets >= 3000 &&'),
 ('system memory waits for the desktop', 'hw/memory.c', '!(g->s.bound && g->chid == 2) && i < 4', 'i < 4'),
 ('a request trips over a fault', 'hw/share.inc', ' || gpu_look(g)) return', ') return'),
 ('a copy meets the fault', 'hw/submit.c', 'if (healthy(g)) goto failed;', 'if (healthy(g)) return -1;'),
 ('a copy that fails is final', 'hw/submit.c', '    if (!g->s.lost) gpu_fault(g, IB_GET);\n    gpu_poll(g);\n', '    if (!g->s.lost) gpu_fault(g, IB_GET);\n'),
 ('a look just before counts', 'hw/submit.c', '    g->looked = 0;\n    if (gpu_poll(g)) return -1;', '    if (gpu_poll(g)) return -1;'),
 ('the whole line of the channel table is compared', 'include/tvk_hw.h', 'GPU_SLOT_OURS 0x80ffffffu', 'GPU_SLOT_OURS 0xffffffffu'),
 ('the wrong slot is watched', 'include/tvk_hw.h', 'return g->chid == 2 ? 0x2608u : 0x2604u;', 'return (void)g, 0x2604u;'),
 ('a copy is watched without a rest', 'hw/submit.c', 'delay_us(g, i < 40 ? 10 : SOON_US)', 'delay_us(g, 10)'),
 ('engines switched off at work', 'hw/video.c', 'g->share.owner[other].chid == 2 && g->share.owner[other].pending) return -1;', '0) return -1;'),
]
bad = 0
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    for folder in ('hw', 'include', 'core'):
        shutil.copytree(v / folder, t / folder)
    for name, rel, old, new in mutants:
        path = t / rel
        whole = path.read_bytes()
        nl = b'\r\n' if b'\r\n' in whole else b'\n'
        old, new = (x.encode().replace(b'\n', nl) for x in (old, new))
        assert whole.count(old) == 1, (name, whole.count(old))
        path.write_bytes(whole.replace(old, new))
        r = subprocess.run([sys.executable, '-B', t / 'hw/side-test/test.py'], capture_output=True, text=True)
        path.write_bytes(whole)
        said = [l for l in r.stderr.splitlines() if l.startswith(('check ', 'model '))]
        print('caught' if said else 'MISSED', name, '|', *(said or r.stderr.splitlines()[:2]), flush=True)
        bad += not said
sys.exit(bool(bad))
