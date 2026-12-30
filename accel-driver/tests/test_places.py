"""The rules for finished pictures on the screen (kext/Places.h), run on the PC."""
import os, subprocess, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
CC = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin")) / "clang++.exe"
SOURCE = r'''
#include "Places.h"
#include <assert.h>
#include <vector>
int main() {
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
class Places(unittest.TestCase):
    def test_places_layout_choice_and_timing(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "t.cpp"; src.write_text(SOURCE)
            subprocess.run([str(CC), "-O1", "-UNDEBUG", "-I", str(ROOT / "kext"), str(src), "-o", str(Path(tmp) / "t.exe")], check=True, cwd=tmp)
            subprocess.run([str(Path(tmp) / "t.exe")], check=True)
if __name__ == "__main__":
    unittest.main()
