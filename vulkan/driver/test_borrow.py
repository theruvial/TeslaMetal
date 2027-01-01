"""The rules for a submit reading a buffer the app maps or unmaps at the same moment (2027-01-01 review).

Runs driver/tvk_borrow.h against a counting stand-in for the backend. The old code unmapped under a reader and
unmapped a mapping the app had just been given.
"""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
device = (here/'tvk_device.c').read_text(encoding='utf8')
# No submit-time read maps or unmaps on its own any more, and the app's two calls go through the rules.
run = device[device.index('tvk_device_run('):device.index('tvk_MapMemory2KHR(')]
for old in ('bool mapped = bo->map != NULL', 'cmapped'):
    assert old not in run, old
assert device.count('tvk_borrow_app_map(') == 1 and device.count('tvk_borrow_app_unmap(') == 1
program = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
typedef intptr_t tvk_dev_t;
struct tvk_bo { void *map; uint16_t borrows; bool borrowed_map; };
static int maps, unmaps, refuse_map, refuse_unmap;
static char memory;
static int tvk_bo_map(tvk_dev_t fd, struct tvk_bo *bo) {
    (void)fd; assert(!bo->map);
    if (refuse_map) return -ENOMEM;
    bo->map = &memory; maps++; return 0;
}
static void tvk_bo_unmap(struct tvk_bo *bo) { assert(bo->map); if (refuse_unmap) return; bo->map = 0; unmaps++; }
#include "tvk_borrow.h"
static void fresh(struct tvk_bo *bo) { *bo = (struct tvk_bo){0}; maps = unmaps = refuse_map = refuse_unmap = 0; }

static void test_a_reader_alone_maps_and_unmaps_once(void) {
    struct tvk_bo bo; fresh(&bo);
    assert(!tvk_borrow_take(1, &bo) && bo.map);
    tvk_borrow_give(&bo);
    assert(!bo.map && maps == 1 && unmaps == 1 && !bo.borrowed_map);
}
static void test_a_reader_leaves_the_apps_mapping_alone(void) {
    struct tvk_bo bo; fresh(&bo);
    assert(!tvk_borrow_app_map(1, &bo));
    assert(!tvk_borrow_take(1, &bo)); tvk_borrow_give(&bo);
    assert(bo.map && maps == 1 && !unmaps);
    assert(tvk_borrow_app_map(1, &bo) == -EEXIST);
    assert(tvk_borrow_app_unmap(&bo) && !bo.map && unmaps == 1);
}
static void test_the_app_unmapping_under_a_reader_keeps_the_mapping_until_the_reader_is_done(void) {
    struct tvk_bo bo; fresh(&bo);
    assert(!tvk_borrow_app_map(1, &bo) && !tvk_borrow_take(1, &bo));
    assert(tvk_borrow_app_unmap(&bo));           /* the app is told it is gone */
    assert(bo.map && !unmaps);                   /* the reader still reads through it */
    tvk_borrow_give(&bo);
    assert(!bo.map && unmaps == 1 && !bo.borrowed_map);
}
static void test_the_app_mapping_under_a_reader_keeps_its_pointer_after_the_reader_is_done(void) {
    struct tvk_bo bo; fresh(&bo);
    assert(!tvk_borrow_take(1, &bo));            /* the reader's own mapping */
    assert(!tvk_borrow_app_map(1, &bo) && maps == 1);
    tvk_borrow_give(&bo);
    assert(bo.map && !unmaps);                   /* the old code unmapped here */
    assert(tvk_borrow_app_unmap(&bo) && !bo.map);
}
static void test_nested_readers_unmap_with_the_last_one(void) {
    struct tvk_bo bo; fresh(&bo);
    assert(!tvk_borrow_take(1, &bo) && !tvk_borrow_take(1, &bo));
    tvk_borrow_give(&bo); assert(bo.map && !unmaps);
    tvk_borrow_give(&bo); assert(!bo.map && maps == 1 && unmaps == 1);
}
static void test_map_unmap_map_under_one_reader_ends_with_the_apps_mapping(void) {
    struct tvk_bo bo; fresh(&bo);
    assert(!tvk_borrow_app_map(1, &bo) && !tvk_borrow_take(1, &bo));
    assert(tvk_borrow_app_unmap(&bo) && !tvk_borrow_app_map(1, &bo));
    tvk_borrow_give(&bo);
    assert(bo.map && maps == 1 && !unmaps);
}
static void test_a_refused_map_takes_no_borrow_and_a_refused_unmap_is_tried_again(void) {
    struct tvk_bo bo; fresh(&bo);
    refuse_map = 1; assert(tvk_borrow_take(1, &bo) == -ENOMEM && !bo.borrows && !bo.borrowed_map);
    refuse_map = 0; assert(!tvk_borrow_take(1, &bo));
    refuse_unmap = 1; tvk_borrow_give(&bo); assert(bo.map && bo.borrowed_map && !bo.borrows);
    assert(tvk_borrow_app_unmap(&bo));           /* not the app's mapping: nothing for it to fail on */
    refuse_unmap = 0; assert(!tvk_borrow_take(1, &bo) && maps == 1);
    tvk_borrow_give(&bo); assert(!bo.map && unmaps == 1);
    assert(!tvk_borrow_app_map(1, &bo)); refuse_unmap = 1;
    assert(!tvk_borrow_app_unmap(&bo) && bo.map); /* the app's own unmap failing is reported */
}
int main(void) {
    test_a_reader_alone_maps_and_unmaps_once();
    test_a_reader_leaves_the_apps_mapping_alone();
    test_the_app_unmapping_under_a_reader_keeps_the_mapping_until_the_reader_is_done();
    test_the_app_mapping_under_a_reader_keeps_its_pointer_after_the_reader_is_done();
    test_nested_readers_unmap_with_the_last_one();
    test_map_unmap_map_under_one_reader_ends_with_the_apps_mapping();
    test_a_refused_map_takes_no_borrow_and_a_refused_unmap_is_tried_again();
    return 0;
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp, 'test.c').write_text(program, encoding='utf8')
    subprocess.run([cc, '-std=c11', '-Wall', '-Werror', '-I', here, 'test.c', '-o', 'test.exe'], cwd=tmp, check=True)
    subprocess.run([Path(tmp, 'test.exe')], check=True)
print('A borrowed mapping outlives its reader only when the app owns it')
