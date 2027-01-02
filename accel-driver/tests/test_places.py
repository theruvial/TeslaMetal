"""The rules for finished pictures on the screen (kext/Places.h), run on the PC."""
import os, subprocess, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
CC = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin")) / "clang++.exe"
SOURCE = r'''
#include "Places.h"
#include "Panel.h"
#include <map>
#include <assert.h>
#include <vector>
struct Chip { std::map<uint32_t, uint32_t> r; unsigned writes = 0;
    uint32_t rd(uint32_t a) { return r.count(a) ? r[a] : 0; }
    void wr(uint32_t a, uint32_t v) { r[a] = v; ++writes; } };
void light() {
    Chip c; TVKPanelLight l;
    // nothing_is_written_when_no_output_drives_a_light
    assert(!l.off(c) && !l.on(c) && !c.writes);
    // the_light_goes_off_and_comes_back_at_the_same_level
    c.r[0x61c880] = 0x5000; c.r[0x61c884] = 0x40002000;
    assert(l.off(c) == 1 && c.r[0x61c884] == 0xc0000000u && c.writes == 1);
    assert(!l.off(c) && c.writes == 1); // off_twice_does_not_forget_the_level
    assert(l.on(c) == 1 && c.r[0x61c884] == 0xc0002000u && !l.on(c) && c.writes == 2);
    // a_chip_that_does_not_answer_or_a_strange_level_is_left_alone
    c.r[0x61c884] = 0x6000; assert(!l.off(c)); c.r[0x61c884] = ~0u; assert(!l.off(c) && c.writes == 2);
}
// The GPU driver restores a cold chip's registers and writes the dark level saved at sleep. That can come before or
// after macOS asks for light (2027-01-02 review). The accelerator calls on() again when it is told about the restore.
void wake_orders() {
    const uint32_t restored = 1u << 31; // the saved dark level, with "take the new value"
    { // the_panel_is_lit_when_the_restore_comes_after_macOS_asked_for_light
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.off(c) == 1);
        assert(l.on(c) == 1);
        c.r[0x61c084] = restored;
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == 0x600);
    }
    { // the_panel_is_lit_when_the_restore_comes_first
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.off(c) == 1);
        c.r[0x61c084] = restored;
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == 0x600);
    }
    { // a_dark_wake_stays_dark_after_the_restore
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.off(c) == 1);
        c.r[0x61c084] = restored;
        const unsigned writes = c.writes;
        assert(!l.off(c) && c.writes == writes && !(c.r[0x61c084] & 0xffffff));
    }
    { // a_brightness_set_while_lit_is_the_one_that_comes_back
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.off(c) == 1 && l.on(c) == 1 && l.set(c, 128));
        c.r[0x61c084] = restored;
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(128, 0xb98));
    }
    { // a_brightness_set_before_the_restore_is_worked_out_again_from_the_real_scale
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.off(c) == 1 && l.on(c) == 1);
        c.r[0x61c080] = 0x412; // the chip lost its power: the firmware's scale, until the restore
        assert(l.set(c, 128));
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = restored;
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(128, 0xb98));
    }
    { // a_brightness_set_while_the_chip_is_still_cold_is_not_lost
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.set(c, 0) && !l.off(c)); // macOS fades to 0 before it switches the display off
        c.r[0x61c080] = c.r[0x61c084] = 0; // no power yet
        l.on(c);
        const unsigned writes = c.writes;
        assert(!l.set(c, 246) && c.writes == writes);
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = restored;
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(246, 0xb98));
    }
    { // a_display_that_wakes_is_never_left_at_the_0_macOS_set_before_the_sleep
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x5e8;
        assert(l.set(c, 246) && l.set(c, 0) && !l.off(c)); // the order the test Mac logged before each sleep
        c.r[0x61c084] = restored;
        assert(!l.off(c) && !(c.r[0x61c084] & 0xffffff)); // a dark wake in between stays dark
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(246, 0xb98));
        c.r[0x61c084] = restored; // the restore after that
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(246, 0xb98));
        assert(l.set(c, 0) && !(c.r[0x61c084] & 0xffffff)); // 0 while the display is on still means dark
    }
    { // the_dimming_before_an_idle_display_sleep_is_not_the_persons_brightness
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x5e8;
        assert(l.set(c, 246) && l.set(c, 1) && l.set(c, 0) && !l.off(c)); // macOS dims to 1, then 0
        c.r[0x61c084] = restored;
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(246, 0xb98));
        assert(l.set(c, 1) && l.off(c) == 1); // switched off while still dimmed
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == tvkDuty(246, 0xb98));
    }
    { // without_a_brightness_from_macOS_the_level_before_the_0_comes_back
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x5e8;
        assert(l.set(c, 0) && !l.off(c) && l.on(c) == 1);
        assert((c.r[0x61c084] & 0xffffff) == tvkDuty(tvkSlider(0x5e8, 0xb98), 0xb98));
    }
    { // with_nothing_known_the_light_is_full_rather_than_off
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98;
        assert(l.set(c, 0) && !l.off(c) && l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == 0xb98);
    }
    { // a_light_the_scripts_switch_on_in_a_dark_wake_is_not_kept_as_the_persons_level
        Chip c; TVKPanelLight l;
        c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x600;
        assert(l.off(c) == 1);
        c.r[0x61c084] = 0x40000412;
        assert(l.off(c) == 1 && !(c.r[0x61c084] & 0xffffff));
        assert(l.on(c) == 1 && (c.r[0x61c084] & 0xffffff) == 0x600);
    }
}
void brightness() {
    // the_slider_follows_the_duty_squared_and_never_goes_black_above_zero
    assert(tvkDuty(0, 0xb98) == 0 && tvkDuty(1, 0xb98) == (0xb98 >> 7) && tvkDuty(128, 0xb98) == 747);
    // macOS_restores_at_most_255_so_that_has_to_be_full_light
    assert(tvkDuty(255, 0xb98) == 0xb98 && tvkDuty(9999, 0xb98) == 0xb98);
    for (uint32_t s = 32; s <= 255; ++s) assert(tvkSlider(tvkDuty(s, 0xb98), 0xb98) + 1 >= s && tvkSlider(tvkDuty(s, 0xb98), 0xb98) <= s);
    assert(tvkSlider(0, 0xb98) == 0 && tvkSlider(0xb98, 0xb98) == 255 && tvkSlider(5, 0) == 255);
    Chip c; TVKPanelLight l;
    assert(!l.set(c, 128) && !c.writes); // no_light_there_nothing_written
    c.r[0x61c080] = 0xb98; c.r[0x61c084] = 0x5e8;
    assert(l.set(c, 128) && c.r[0x61c084] == (0x80000000u | 747));
    // a_brightness_chosen_while_the_display_sleeps_comes_with_the_wake
    l.off(c); assert((c.r[0x61c084] & 0xffffff) == 0);
    const unsigned writes = c.writes;
    assert(l.set(c, 255) && c.writes == writes);
    assert(l.on(c) == 1 && c.r[0x61c084] == (0x80000000u | 0xb98));
}
int main() {
    brightness();
    light();
    wake_orders();
    // every_pixel_has_its_own_place_inside_the_picture
    std::vector<bool> used(0x640000 / 4);
    for (unsigned y = 0; y < 800; ++y) for (unsigned x = 0; x < 1280; ++x) {
        const uint32_t at = tvkPlaceAt(x, y);
        assert(at < 0x640000 && !(at & 3) && !used[at / 4]);
        used[at / 4] = true;
    }
    // measured on the test Mac: word 6 is pixel (2,1), 17 (5,0), 63 (15,3), 95 (7,7), 127 (15,7)
    assert(tvkPlaceAt(2, 1) == 24 && tvkPlaceAt(5, 0) == 68 && tvkPlaceAt(15, 3) == 252 && tvkPlaceAt(7, 7) == 380 && tvkPlaceAt(15, 7) == 508);
    assert(tvkPlaceAt(0, 8) == 512 && tvkPlaceAt(15, 31) == 2044 && tvkPlaceAt(16, 0) == 2048 && tvkPlaceAt(0, 32) == 32 * 8192);
    // the_place_on_the_screen_or_waiting_is_never_drawn_into
    for (int s = -1; s < 4; ++s) for (int q = -2; q < 4; ++q) for (int l = -2; l < 4; ++l) {
        const int p = tvkFreePlace(s, q, l);
        assert(p >= 0 && p < 4 && p != s && p != q && p != l);
    }
    // a_switch_waits_for_the_end_of_the_picture
    assert(!tvkUntilBlank(843) && !tvkUntilBlank(907) && !tvkUntilBlank(0) && !tvkUntilBlank(30));
    assert(tvkUntilBlank(842) == 18 && tvkUntilBlank(31) > 14000 && tvkUntilBlank(31) < 16667);
}
'''
class PanelSignal(unittest.TestCase):
    def test_the_two_kexts_use_the_same_number_for_a_restored_chip(self):
        define = "#define TVK_MESSAGE_CHIP_RESTORED iokit_vendor_specific_msg(1)"
        for path in (ROOT / "kext/Panel.inc", ROOT.parent / "vulkan/kext/TVKGPU.cpp"):
            self.assertIn(define, path.read_text(encoding="utf8"), path)

    def test_the_accelerator_listens_and_stops_listening(self):
        panel = (ROOT / "kext/Panel.inc").read_text(encoding="utf8")
        self.assertIn("panelListen();", panel[panel.index("static void panelWork("):])
        self.assertIn("tvkPanelForget();", (ROOT / "kext/TVKAccel.cpp").read_text(encoding="utf8"))

# panelWork itself, with stand-ins for the kernel. Only the parts that need more of it are cut out.
ORDERS = r'''
#include <assert.h>
#include <map>
#include <stdint.h>
#include <stddef.h>
typedef void *thread_call_param_t; typedef int *thread_call_t; typedef int IOReturn; typedef uint32_t UInt32; typedef size_t vm_size_t;
struct IOService; struct IONotifier { void remove() {} };
enum { kIOReturnSuccess = 0 };
#define iokit_vendor_specific_msg(n) n
static int wakes; static void thread_call_enter(thread_call_t) { ++wakes; }
#define IOLog(...) ((void)0)
struct { bool bar = true; std::map<uint32_t, uint32_t> r;
    uint32_t rd(uint32_t a) { return r.count(a) ? r[a] : 0; }
    void wr(uint32_t a, uint32_t v) { r[a] = v; } } screenSwitch;
PANEL
static uint32_t lit() { return screenSwitch.r[0x61c084] & 0xffffff; }
static void run() { panelWork(nullptr, nullptr); }
int main() {
    static int call; panelCall = &call;
    screenSwitch.r[0x61c080] = 0xb98; screenSwitch.r[0x61c084] = 0x5e8;
    tvkPanelPower(true); run();
    tvkPanelBrightness(246); run(); assert(lit() == tvkDuty(246, 0xb98));
    tvkPanelBrightness(0); run(); tvkPanelPower(false); run(); assert(!lit());
    // a_brightness_and_the_restore_in_one_run_still_switch_the_light_off_in_a_dark_wake
    screenSwitch.r[0x61c084] = 0x412; // the start-up scripts lit it
    tvkPanelBrightness(0);
    chipRestored(nullptr, nullptr, TVK_MESSAGE_CHIP_RESTORED, nullptr, nullptr, 0);
    run(); assert(!lit());
    // the_full_wake_after_it_is_lit
    tvkPanelPower(true); run(); assert(lit() == tvkDuty(246, 0xb98));
    // a_brightness_alone_switches_nothing
    screenSwitch.r[0x61c084] = 0x80000000u; tvkPanelBrightness(128); run(); assert(lit() == tvkDuty(128, 0xb98));
}
'''
class PanelOrders(unittest.TestCase):
    def test_the_light_follows_the_latest_order_when_events_share_a_run(self):
        panel = (ROOT / "kext/Panel.inc").read_text(encoding="utf8").replace("\r\n", "\n")
        a, b = panel.index("static void panelListen() {"), panel.index("static void panelWork(")
        panel = panel[:a] + "static void panelListen() {}\nstatic bool blackPicture() { return false; }\n" + panel[b:]
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "o.cpp"; src.write_text(ORDERS.replace("PANEL", panel))
            subprocess.run([str(CC), "-O1", "-UNDEBUG", "-I", str(ROOT / "kext"), str(src), "-o", str(Path(tmp) / "o.exe")], check=True, cwd=tmp)
            subprocess.run([str(Path(tmp) / "o.exe")], check=True)

class Places(unittest.TestCase):
    def test_places_layout_choice_and_timing(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "t.cpp"; src.write_text(SOURCE)
            subprocess.run([str(CC), "-O1", "-UNDEBUG", "-I", str(ROOT / "kext"), str(src), "-o", str(Path(tmp) / "t.exe")], check=True, cwd=tmp)
            subprocess.run([str(Path(tmp) / "t.exe")], check=True)
if __name__ == "__main__":
    unittest.main()
