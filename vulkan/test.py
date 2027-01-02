"""Offline regression suite. A failure stops the run and keeps the stage name."""
from pathlib import Path
import os, subprocess, sys, tempfile
root=Path(__file__).resolve().parent
os.chdir(root)
sys.path.insert(0,str(root/'build-tools'))
from link import missing_symbols
from raw.measure import summarize
def snapshot(n):
    return dict(lost=0,batches=n,total=dict(scanned_bytes=100*n,upload_bytes=4*n,
                merge_bytes=32*n,upload_ns=700*n,merge_ns=300*n))
trial=dict(frames=3,elapsed_ms=100,submit_ms=42,first_error=None)
sample=summarize(snapshot(5),trial,snapshot(9))
assert sample['reached_30_fps'] and sample['per_batch']['upload_bytes']==4
assert not sample['reached_60_fps']
assert summarize(snapshot(0), dict(trial, frames=6), snapshot(6))['reached_60_fps']
assert sample['submit_ms_per_frame']==14 and sample['shadow_ms_including_setup']==0.004
try:
    summarize(snapshot(9),trial,snapshot(5))
except ValueError:
    pass
else:
    raise AssertionError('accepted reset counters')
assert missing_symbols([
 '(undefined) weak external _tvk_Missing',
 '(undefined) weak external _tvk_Implemented',
 '000002 (__TEXT,__text) private external _tvk_Implemented',
 '(undefined) external _required',
 '(undefined) weak external _required'
]) == (['_required'],['_tvk_Missing'])
# A function local to one object file does not satisfy another file's reference (2027-01-01 review).
assert missing_symbols([
 '(undefined) weak external _tvk_Hidden',
 '000004 (__TEXT,__text) non-external _tvk_Hidden',
]) == ([],['_tvk_Hidden'])
for script in [Path('build-on-mac.sh'),*Path('.').glob('*/build.sh'),Path('raw/run.sh'),Path('install/manage.sh'),Path('install/swap-kext.sh')]:
    assert b'\r' not in script.read_bytes(),script
    bash=Path('C:/Program Files/Git/bin/bash.exe')
    if bash.exists():
        subprocess.run([bash,'--noprofile','--norc','-n',script.as_posix()],check=True)
    else:
        print('SKIPPED: shell syntax of',script.as_posix(),'(no bash at',str(bash)+')',flush=True)
def run(*args):
    print('Running',*args,flush=True)
    subprocess.run([sys.executable,'-B',*args],check=True,timeout=240)
for path in ['core/tests.py','backend/tests.py','memory-tests/test.py','kext/test.py']:
    run(path)
with tempfile.TemporaryDirectory(dir=root) as tmp:
    trace=Path(tmp)/'trace.txt'
    run('fake/test.py','--trace',trace)
    run('review/check.py','--trace',trace)
run('driver/test_sync.py')
run('driver/test_bda.py')
run('driver/test_names.py')
run('driver/test_block_threads.py')
run('driver/test_code_space.py')
run('driver/test_lazy_flush.py')
run('driver/test_pass_tables.py')
run('driver/test_reuse.py')
run('driver/test_tile32.py')
run('vulkan-tests/tests.py')
run('build-tools/build.py','--cross')
run('build-tools/legacy.py')
run('review/live.py')
run('live/check.py')
run('features/check.py')
run('driver/test_wsi.py')
run('driver/test_varyings.py')
run('driver/test_format_query.py')
run('driver/test_wide_formats.py')
run('driver/test_txc_full.py')
run('driver/test_bind_memory.py')
run('driver/test_inside.py')
run('driver/test_units.py')
run('driver/test_meta_cond.py')
run('driver/test_query_order.py')
run('driver/test_layout_limits.py')
run('driver/test_device_locks.py')
run('driver/test_borrow.py')
run('hw/share-test/test.py')
run('hw/share-test/test_move_in.py')
run('hw/show-test/test.py')
run('hw/video-test/test.py')
run('hw/side-test/test.py')
run('video/test.py')
run('install/check.py')
run('review/direct.py')
run('review/clocks.py')
print('Offline checks passed. SDK and hardware runs are separate.')
