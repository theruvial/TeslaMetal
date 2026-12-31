// Hands macOS's screen colour table to TVKScreen. Why (2026-12-31): under the accelerated desktop macOS never calls the
// screen driver's gamma method, so tints and calibration did nothing on the test Mac, while CoreGraphics still reads the table back.
// Public calls only. It looks once a second and tells the driver only of a change. Runs at login (follow.sh); stopping
// it puts the colours back to plain. SPDX-License-Identifier: GPL-3.0-only
#include <ApplicationServices/ApplicationServices.h>
#include <IOKit/IOKitLib.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "Follow.h"

static volatile sig_atomic_t stopping;
static void stop(int signal) { (void)signal; stopping = 1; }

// Our screen driver marks itself when it takes tables (tvkcolour=1). 0 when there is none.
static io_service_t screen(void) {
    io_iterator_t found = 0;
    if (IOServiceGetMatchingServices(0, IOServiceMatching("IOFramebuffer"), &found)) return 0;
    io_service_t s, ours = 0;
    while ((s = IOIteratorNext(found))) {
        CFTypeRef mark = ours ? NULL : IORegistryEntryCreateCFProperty(s, CFSTR("TVKColourFollow"), NULL, 0);
        if (mark) { ours = s; CFRelease(mark); } else IOObjectRelease(s);
    }
    IOObjectRelease(found);
    return ours;
}

static kern_return_t give(io_service_t to, const uint16_t *words) {
    CFDataRef data = CFDataCreate(NULL, (const UInt8 *)words, TVK_FOLLOW_WORDS * sizeof *words);
    if (!data) return KERN_RESOURCE_SHORTAGE;
    const kern_return_t r = IORegistryEntrySetCFProperty(to, CFSTR("TVKColourValues"), data);
    CFRelease(data);
    return r;
}

static void say(const uint16_t *w, kern_return_t r) {
    static unsigned lines;
    if (lines++ >= 100) return; // a tint app fading for hours must not fill the disk
    printf("table sent: full red %u green %u blue %u of %u, 0x%x\n", w[255], w[511], w[767], TVK_FOLLOW_FULL, r);
    fflush(stdout);
}

int main(void) {
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    const io_service_t to = screen();
    if (!to) { puts("no screen driver that takes colour tables (boot argument tvkcolour=1); nothing to do"); return 0; }
    static uint16_t sent[TVK_FOLLOW_WORDS], next[TVK_FOLLOW_WORDS];
    static CGGammaValue r[TVK_FOLLOW_ENTRIES], g[TVK_FOLLOW_ENTRIES], b[TVK_FOLLOW_ENTRIES];
    int have = 0;
    time_t last = time(NULL);
    while (!stopping) {
        uint32_t n = 0;
        const time_t now = time(NULL);
        if (now - last > 5) have = 0; // the Mac slept, and the chip may have lost its table
        last = now;
        if (!CGGetDisplayTransferByTable(CGMainDisplayID(), TVK_FOLLOW_ENTRIES, r, g, b, &n) &&
            tvkFollowTable(r, g, b, n, next) && (!have || memcmp(sent, next, sizeof sent))) {
            const kern_return_t result = give(to, next);
            say(next, result);
            if (!result) { memcpy(sent, next, sizeof sent); have = 1; }
        }
        sleep(1);
    }
    static const float plain[2] = { 0, 1 };
    tvkFollowTable(plain, plain, plain, 2, next);
    give(to, next);
    IOObjectRelease(to);
    return 0;
}
