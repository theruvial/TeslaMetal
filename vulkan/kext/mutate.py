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
 ('a player takes the browser place', 'kext/TVKGPU.cpp', 'TVKGPUClient::ours() ? GPU_PLAYER : GPU_APP', 'TVKGPUClient::ours() ? GPU_APP : GPU_APP'),
 ('a browser takes the player place', 'kext/TVKGPU.cpp', 'g->share.owners>GPU_PLAYER && TVKGPUClient::ours()', 'g->share.owners>GPU_PLAYER'),
 ('the third place without its switch', 'kext/TVKGPU.cpp', 'arg("tvkplayer")==1 ? 3 : 2', '3'),
 ('sleep image for two', 'kext/TVKGPU.cpp', '*g->share.owners<<20', '*2<<20'),
 ('a failed browser stops the player', 'kext/TVKGPU.cpp', 'if (app && g->share.owner[role].failed)', 'if (app && g->share.owner[GPU_APP].failed)'),
 ('a switch for side by side that does nothing', 'kext/TVKGPU.cpp', 'g->share.owners>GPU_PLAYER && arg("tvkside")==1;', 'false;'),
 ('side by side without its switch', 'kext/TVKGPU.cpp', 'g->share.owners>GPU_PLAYER && arg("tvkside")==1;', 'g->share.owners>GPU_PLAYER;'),
 ('the turn ends the video beside', 'kext/TVKGPU.cpp', 'if (!g->share.side) finish(true);', 'if (1) finish(true);'),
 ('the timer forgets the video beside', 'kext/TVKGPU.cpp', '        s->finishAll(false);', '        s->finish(false);'),
 ('a wait does not look beside', 'kext/TVKGPU.cpp', 'g->share.owner[role].live) dev->finishBeside(false);', '0) dev->finishBeside(false);'),
 ("another video channel ends the player's job unmerged", 'kext/TVKGPU.cpp', 'if (video || (other<GPU_OWNERS', 'if ((other<GPU_OWNERS'),
 ("the same with the player's turn", 'kext/TVKGPU.cpp', 'if (to==GPU_PLAYER || video || g->chid!=2)', 'if (to==GPU_PLAYER || g->chid!=2)'),
 ('a request trips over a fault', 'kext/TVKGPU.cpp', '        dev->look();\n', ''),
 ('a screen copy trips over a fault', 'kext/Present.inc', '    look(); // as a request', '    // as a request'),
 ('a video waits for the desktop', 'kext/TVKGPU.cpp', 'return g->share.side && role == GPU_PLAYER &&', 'return false && role == GPU_PLAYER &&'),
 ('a dark panel is not applied', 'kext/Wake.h', '(value || at == 0x61c084)', 'value'),
 ('asleep with video on', 'kext/Wake.h', ' & ~0x05428002u', ''),
 ('no video after a sleep', 'kext/TVKGPU.cpp', '        reloadVideo();\n        IOLog(', '        IOLog('),
 ('no video after a sleep with sharing', 'kext/TVKGPU.cpp', '        reloadVideo();\n        for (auto &guest', '        for (auto &guest'),
 ('video comes back though switched off', 'kext/TVKGPU.cpp', 'if (!rc) dev->keepVideo(nullptr);', ''),
 ('the firmware copy is leaked', 'kext/TVKGPU.cpp', '    biosImage = nullptr;\n    keepVideo(nullptr);', '    biosImage = nullptr;'),
 ('a replay without a wake', 'kext/TVKGPU.cpp', 'wakeSwitch && woke && !sleeping', 'wakeSwitch && !sleeping'),
 ('buffer route tries the port', 'kext/Relight.h', 'if (route != 2) {', 'if (1) {'),
 ('port route falls back to the buffer', 'kext/Relight.h', 'if (route != 1) {', 'if (1) {'),
 ('chosen 610010 overwritten', 'kext/Relight.h', 'if (inst != ~0u) io.wr(0x610010, inst);', ''),
 ('every table tried when one is asked', 'kext/Relight.h', 'i < (variant ? variant : unsigned(Kinds))', 'i < unsigned(Kinds)'),
 ('choices stick to the next wake', 'kext/Replay.h', 'relight.route = relight.variant = 0;', ''),
]
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    for folder in ('hw', 'include', 'core', 'kext', 'tools'):
        shutil.copytree(v / folder, t / folder)
    for name, rel, old, new in mutants:
        path = t / rel
        whole = path.read_bytes()
        assert whole.count(old.encode()) == 1, name
        path.write_bytes(whole.replace(old.encode(), new.encode()))
        r = subprocess.run([sys.executable, '-B', t / 'kext/test.py'], capture_output=True, text=True)
        path.write_bytes(whole)
        why = r.stderr.strip().splitlines()[-1:] or ['']
        # A trap in the test ends Python without a word. A mutant that doesn't compile proves nothing.
        trap = r.returncode & 0xffffffff == 0xc000001d and not r.stderr
        assert r.returncode and ('failed at checks.cpp' in why[0] or trap), (name, r.stderr[-600:])
        print('caught', name, '|', why[0], r.returncode, flush=True)
