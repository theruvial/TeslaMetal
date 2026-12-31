"""Picture switches through the engine's own list after a system sleep (kext/Feed.h), run on the PC."""
import os, subprocess, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
CC = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin")) / "clang++.exe"
SOURCE = r'''
#include "Feed.h"
#include <assert.h>
#include <map>
struct Engine { // reads its list from GET to PUT, and stops at a refusal or a step until it is answered
    std::map<uint32_t, uint32_t> r, taken; uint32_t words[1024] = {}, refuse = 0, seen = 0, updates = 0, jumps = 0, said = 0;
    bool dead = false; unsigned waits = 0, flushed = 0;
    uint32_t word = TVKFeed::Ready; uint32_t state() { return word; }
    uint32_t rd(uint32_t a) { if (a == TVKFeed::Get) step(); return r[a]; }
    void wr(uint32_t a, uint32_t v) {
        if (a == 0x610020 || a == 0x610024) { r[a] &= ~v; return; }
        if (a == TVKFeed::Put) assert(flushed == v || !v); // in memory before the engine is told
        r[a] = v;
    }
    void list(uint32_t at, uint32_t v) { assert(at < 1024); words[at] = v; }
    void flush(uint32_t at) { flushed = 4 * (at + 1); }
    void wait() { ++waits; }
    void refused(uint32_t, uint32_t) { ++said; }
    void step() {
        uint32_t &get = r[TVKFeed::Get];
        while (!dead && get != r[TVKFeed::Put] && !(r[0x610024] & 0x70) && !(r[0x610020] & 0x1f0000)) {
            const uint32_t w = words[get / 4];
            if (w == TVKFeed::Jump) { get = 0; ++jumps; continue; }
            assert((w >> 18) == 1 && get + 8 <= 4096);
            const uint32_t method = w & 0x1ffc, value = words[get / 4 + 1];
            get += 8; ++seen;
            if (method == refuse) { r[0x610020] = 0x10000; r[0x610080] = method; continue; }
            taken[method] = value;
            if (method == 0x80) { ++updates; r[0x610024] = 0x10; }
        }
    }
};
int main() {
    Engine e;
    // at_a_normal_start_there_is_no_list_and_the_port_is_used
    e.r[0x610204] = 1; e.r[0x610200] = 0x0d050029; assert(!TVKFeed::on(e));
    e.r[0x610204] = 0x29201; assert(!TVKFeed::on(e)); // stopped: not reading
    e.r[0x610200] = 0x2d0b001b; assert(TVKFeed::on(e));
    // while_the_chip_driver_works_on_the_list_it_is_not_ours
    e.word = TVKFeed::Busy; assert(!TVKFeed::on(e) && TVKFeed::busy(e));
    e.word = 0; assert(!TVKFeed::on(e) && !TVKFeed::busy(e));
    e.word = TVKFeed::Ready; assert(TVKFeed::on(e));
    // switches_go_on_after_the_list_the_wake_left_and_wrap_at_the_end_of_the_page
    e.r[TVKFeed::Put] = e.r[TVKFeed::Get] = 0x1b8;
    for (uint32_t i = 0; i < 2000; ++i) {
        assert(TVKFeed::send(e, 0x860, i) && TVKFeed::send(e, 0x80, 0));
        assert(e.taken[0x860] == i);
    }
    assert(e.seen == 4000 && e.updates == 2000 && e.jumps == 7 && !e.said);
    // a_refused_method_is_reported_and_the_next_one_still_works
    e.refuse = 0x860; assert(!TVKFeed::send(e, 0x860, 5) && e.said == 1);
    e.refuse = 0; assert(TVKFeed::send(e, 0x860, 6) && e.taken[0x860] == 6);
    // an_engine_that_stopped_reading_is_given_up_in_time
    e.dead = true; e.waits = 0; assert(!TVKFeed::send(e, 0x860, 7) && e.waits <= 4000);
    assert(!TVKFeed::send(e, 0x860, 8)); // and nothing is written over what it has not read
    e.r[TVKFeed::Put] = 0xffffffff; assert(!TVKFeed::send(e, 0x860, 9)); // a chip that does not answer
}
'''
class Feed(unittest.TestCase):
    def test_switches_use_the_list_only_after_a_sleep_and_never_overrun_it(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "t.cpp").write_text(SOURCE)
            exe = Path(d) / "t.exe"
            subprocess.run([CC, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-pragma-once-outside-header", "-I", ROOT / "kext", Path(d) / "t.cpp", "-o", exe], check=True)
            subprocess.run([exe], check=True, timeout=30)
if __name__ == "__main__":
    unittest.main()
