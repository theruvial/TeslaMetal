// Test Mac only. Reads and sets the screen's colour table through CoreGraphics, the public way profiles and tint apps go.
//   tvkcolour show              capacity and the full-white values macOS holds now
//   tvkcolour tint R G B SECS   scale each channel (0..1) for SECS seconds, then back. "tint 1 0.8 0.6 20" is a warm evening.
// macOS drops a program's table when the program ends, so nothing stays behind. SPDX-License-Identifier: GPL-3.0-only
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void show(CGDirectDisplayID d) {
    CGGammaValue r[256], g[256], b[256];
    uint32_t n = 0;
    const CGError e = CGGetDisplayTransferByTable(d, 256, r, g, b, &n);
    printf("capacity %u, read %d, %u entries, full red %.3f green %.3f blue %.3f\n", CGDisplayGammaTableCapacity(d), e, n,
           n ? r[n - 1] : 0, n ? g[n - 1] : 0, n ? b[n - 1] : 0);
}

int main(int argc, char **argv) {
    const CGDirectDisplayID d = CGMainDisplayID();
    if (argc == 2 && !strcmp(argv[1], "show")) { show(d); return 0; }
    if (argc != 6 || strcmp(argv[1], "tint")) { fprintf(stderr, "usage: %s show | tint R G B SECONDS\n", argv[0]); return 2; }
    float top[3];
    for (int i = 0; i < 3; ++i) {
        top[i] = strtof(argv[2 + i], 0);
        if (!(top[i] >= 0.1f && top[i] <= 1)) { fprintf(stderr, "R G B are 0.1 to 1\n"); return 2; }
    }
    const int seconds = atoi(argv[5]);
    if (seconds < 1 || seconds > 36000) { fprintf(stderr, "SECONDS is 1 to 36000\n"); return 2; }
    const CGError e = CGSetDisplayTransferByFormula(d, 0, top[0], 1, 0, top[1], 1, 0, top[2], 1);
    printf("set %d\n", e);
    show(d);
    fflush(stdout);
    sleep((unsigned)seconds);
    CGDisplayRestoreColorSyncSettings();
    show(d);
    return e ? 1 : 0;
}
