"""Each sharing fix in the kext taken out again must fail a named check (2026-12-30)."""
import os, shutil, subprocess, sys, tempfile
from pathlib import Path
v = Path(__file__).resolve().parents[1]
mutants = [
 ('a look takes the turn', 'hw/share.inc', 'if (h->op==TVK_OP_GET_INFO || h->op==TVK_OP_SYSTEM) return', 'if (0) return'),
 ('a look takes the turn in the kext', 'kext/TVKGPU.cpp', ' && q->op!=TVK_OP_GET_INFO && q->op!=TVK_OP_SYSTEM && !dev->choose(id)', ' && !dev->choose(id)'),
 ('a look waits for the desktop', 'kext/TVKGPU.cpp', ' && q->op!=TVK_OP_GET_INFO && q->op!=TVK_OP_SYSTEM)\n            waited|=', ')\n            waited|='),
 ('no desktop refuses a close', 'kext/Present.inc', 'g->share.owner[GPU_DESKTOP].id && !choose', '!choose'),
 ('failed switch reads as unsupported', 'kext/Present.inc', '        return kIOReturnError;\n    finish(true);', '        return kIOReturnUnsupported;\n    finish(true);'),
 ("an app's reset blocks a publish", 'kext/Present.inc', 'gpu_owner_resets(g,GPU_DESKTOP) != p.resets', 'g->resets != p.resets'),
 ("an app's reset blocks a flip", 'kext/Present.inc', 'match->resets == gpu_owner_resets(g,GPU_DESKTOP)', 'match->resets == g->resets'),
 ('a taken place is not named', 'kext/TVKGPU.cpp', 'setProperty("TVKBusyFor",&pid', 'if (!pid) setProperty("TVKBusyFor",&pid'),
 ('a signal spins', 'kext/TVKGPU.cpp', 'delta,THREAD_UNINT);\n            }\n        }', 'delta,THREAD_ABORTSAFE);\n            }\n        }'),
 ('logout while waiting', 'kext/TVKGPU.cpp', 'waited && !admitted()', 'waited && !dev'),
 ('anyone may replay a wake', 'kext/TVKGPU.cpp', 'if (kauth_cred_getuid(kauth_cred_get()) || !TVKGPUClient::privileged(current_task(), false, false))', 'if (0)'),
 ('a dark wake forgets the sleep', 'kext/TVKGPU.cpp', 'IOLog("TVKGPU: power back\\n");', 'going = false;'),
 ('no video after a sleep', 'kext/TVKGPU.cpp', '        reloadVideo();\n        IOLog(', '        IOLog('),
 ('no video after a sleep with sharing', 'kext/TVKGPU.cpp', '        reloadVideo();\n        if (deferredApp)', '        if (deferredApp)'),
 ('video comes back though switched off', 'kext/TVKGPU.cpp', 'if (!rc) dev->keepVideo(nullptr);', ''),
 ('the firmware copy is leaked', 'kext/TVKGPU.cpp', '    biosImage = nullptr;\n    keepVideo(nullptr);', '    biosImage = nullptr;'),
 ('a replay without a wake', 'kext/TVKGPU.cpp', 'wakeSwitch && woke && !sleeping', 'wakeSwitch && !sleeping'),
 ('buffer route tries the port', 'kext/Relight.h', 'if (route != 2) {', 'if (1) {'),
 ('port route falls back to the buffer', 'kext/Relight.h', 'if (route != 1) {', 'if (1) {'),
 ('chosen 610010 overwritten', 'kext/Relight.h', 'if (inst != ~0u) io.wr(0x610010, inst);', ''),
 ('every table tried when one is asked', 'kext/Relight.h', 'i < (variant ? variant : unsigned(Kinds))', 'i < unsigned(Kinds)'),
 ('choices stick to the next wake', 'kext/Replay.h', 'relight.route = relight.variant = 0;', ''),
 ('media process takes the app slot', 'kext/TVKGPU.cpp', 'if (exactName("plugin-container",name)) return GPU_MEDIA;', 'if (exactName("plugin-container",name)) return GPU_APP;'),
 ('loader takes a slot', 'kext/TVKGPU.cpp', '(loader ? 0 : sharing ? gpu_enroll(g,role)', '(sharing ? gpu_enroll(g,role)'),
 ('media may import', ['kext/TVKGPU.cpp', 'kext/TVKGPU.cpp', 'hw/share.inc'],
  ['(q->op==TVK_OP_IMPORT && (media || g->share.mode!=2))',
   'app ? !media && g->share.mode==2 && namedRole(owner)==GPU_APP',
   'if (role==MEDIA && h->op==TVK_OP_IMPORT) return TVK_E_PERM;'],
  ['(q->op==TVK_OP_IMPORT && g->share.mode!=2)',
   'app ? g->share.mode==2',
   '']),
 ('media may read status', 'kext/TVKGPU.cpp', '(media && q->op==TVK_OP_STATUS)', '(0 && q->op==TVK_OP_STATUS)'),
 ('video latch never sets', 'kext/TVKGPU.cpp', '            videoOff = true;', '            videoOff = false;'),
 ('latched video starts again', 'kext/TVKGPU.cpp', 'if (images && dev->videoOff) {', 'if (0) {'),
 ('latched media submits anyway', 'kext/TVKGPU.cpp', 'if (media && dev->videoOff && (q->op==TVK_OP_SUBMIT || q->op==TVK_OP_CHANNEL_CREATE))', 'if (0)'),
 ('bad fence latches video', 'kext/TVKGPU.cpp', 'if (!videoOff && g->share.mode && g->video_hung) {', 'if (!videoOff && g->share.mode && (g->video_hung || g->share.owner[GPU_MEDIA].failed)) {'),
 ('display sleep parks without image', 'kext/TVKGPU.cpp', 'if (ok && (g->recover || sharing)) {', 'if (ok && g->recover) {'),
]
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    for folder in ('hw', 'include', 'core', 'kext', 'tools'):
        shutil.copytree(v / folder, t / folder)
    for name, rel, old, new in mutants:
        rels = rel if isinstance(rel, list) else [rel]
        olds = old if isinstance(old, list) else [old]
        news = new if isinstance(new, list) else [new]
        saved = {}
        for rel_i, o, n in zip(rels, olds, news):
            path = t / rel_i
            if path not in saved:
                saved[path] = path.read_bytes()
            body = path.read_bytes()
            if body.count(o.encode()) != 1:  # checkout may use CRLF
                o = o.replace('\n', '\r\n'); n = n.replace('\n', '\r\n')
            assert body.count(o.encode()) == 1, name
            path.write_bytes(body.replace(o.encode(), n.encode()))
        r = subprocess.run([sys.executable, '-B', t / 'kext/test.py'], capture_output=True, text=True)
        for path, whole in saved.items():
            path.write_bytes(whole)
        why = r.stderr.strip().splitlines()[-1:] or ['']
        # A trap in the test ends Python without a word. A mutant that doesn't compile proves nothing.
        trap = r.returncode & 0xffffffff == 0xc000001d and not r.stderr
        assert r.returncode and ('failed at checks.cpp' in why[0] or trap), (name, r.stderr[-600:])
        print('caught', name, '|', why[0], r.returncode, flush=True)
