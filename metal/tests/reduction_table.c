// Print tvReduction() for the test's size table.
// Desktop.h is the live header from metal (copied next to this
// file by the test, or pointed to with -I). Plain C; no driver code runs.
#include <stdio.h>
#include "Desktop.h"

int main(void) {
    static const struct { size_t w, h, ch; } cases[] = {
        {1280, 800, 4}, {1440, 900, 4}, {1600, 900, 4}, {1680, 1050, 4},
        {1920, 1080, 4}, {2048, 1536, 4}, {2560, 1600, 4}, {3840, 2160, 4},
        {800, 600, 4}, {1024, 768, 1}, {4096, 4096, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        printf("%zu %zu %zu %u\n", cases[i].w, cases[i].h, cases[i].ch,
               tvReduction(cases[i].w, cases[i].h, cases[i].ch));
    return 0;
}
