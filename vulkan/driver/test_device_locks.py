"""A device creation that fails late gives back what it made, and the sampler table is read under its lock
(2027-01-01 review).

Source checks: both need Mesa's runtime, which the host checks do not have.
"""
from pathlib import Path

here = Path(__file__).resolve().parent
device = (here/'tvk_device.c').read_text(encoding='utf8')
draw = (here/'tvk_cmd_draw.c').read_text(encoding='utf8')
freed = device[device.index('static void\ntvk_device_free_locks('):]
freed = freed[:freed.index('\n}\n')]
made = device[device.index('simple_mtx_init(&dev->code_lock'):]
made = made[:made.index('tvk_setup_engines(dev)')]
for line in made.splitlines():
    if 'simple_mtx_init(&' in line:
        assert line.split('&')[1].split(',')[0].join(('simple_mtx_destroy(&', ');')) in freed, line
assert '_mesa_hash_table_u64_destroy(dev->bo_refs);' in freed
failed = device[device.index('\nfail_chan:'):device.index('\nfail_fd:')]
assert 'tvk_device_free_locks(dev);' in failed
destroyed = device[device.index('\ntvk_DestroyDevice('):]
assert 'tvk_device_free_locks(dev);' in destroyed[:destroyed.index('\n}\n')]
read = draw.index('dev->tsc_smp[d->tsc]')
lock = draw.rindex('simple_mtx_lock(&dev->txc_lock);', 0, read)
unlock = draw.index('simple_mtx_unlock(&dev->txc_lock);', read)
# one lock around the loop over the units, nothing else unlocking in between
assert read - lock < 400 and unlock - read < 300 and 'simple_mtx_unlock' not in draw[lock:read]
print('A failed creation frees its locks, and the sampler table is read under its lock')
