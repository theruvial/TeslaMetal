// Hands macOS's screen colour table to TVKScreen. Why (2026-12-31): under the accelerated desktop macOS never calls the
// screen driver's gamma method, so tints and calibration did nothing on the test Mac, while CoreGraphics still reads the table back.
// Public calls only. It looks twice a second, is woken when Night Shift's file changes, fades in 30 steps a second,
// and tells the driver only of a change. At rest it does nothing else. Runs at login (follow.sh); stopping
// it puts the colours back to plain. SPDX-License-Identifier: GPL-3.0-only
#include <ApplicationServices/ApplicationServices.h>
#include <IOKit/IOKitLib.h>
#include <fcntl.h>
#include <sys/event.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "Follow.h"
#include "Night.h"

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

// Night Shift's temperature while it is on (night.c writes the file), else 0.
static double night(void) {
    char text[32] = { 0 };
    FILE *f = fopen(TVK_NIGHT_FILE, "r");
    if (!f) return 0;
    if (!fgets(text, sizeof text, f)) text[0] = 0;
    fclose(f);
    return tvkNightParse(text);
}

// Sleeps for the given time, or less when the folder of Night Shift's file changes (night.c replaces the file).
static void rest(double seconds) {
    static int queue = -1, folder = -1;
    if (queue < 0) queue = kqueue();
    if (folder < 0 && queue >= 0 && (folder = open(TVK_NIGHT_FOLDER, O_EVTONLY)) >= 0) {
        struct kevent watch;
        EV_SET(&watch, folder, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE, 0, 0);
        kevent(queue, &watch, 1, 0, 0, 0);
    }
    if (seconds < 0.001) seconds = 0.001;
    const struct timespec wait = { (time_t)seconds, (long)((seconds - (time_t)seconds) * 1e9) };
    struct kevent happened;
    if (queue < 0) nanosleep(&wait, 0);
    else kevent(queue, 0, 0, &happened, 1, &wait);
}

static void say(const uint16_t *w, kern_return_t r) {
    static unsigned lines;
    if (lines++ >= 1000) return; // a slider dragged or a tint fading for hours must not fill the disk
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
    static uint16_t base[TVK_FOLLOW_WORDS]; // what CoreGraphics holds, without Night Shift
    int have = 0, read = 0;
    double look = 0; // when to ask CoreGraphics again
    time_t last = time(NULL);
    TVKFade fade;
    tvkFadeStart(&fade);
    while (!stopping) {
        const time_t wall = time(NULL);
        if (wall - last > 5) have = 0, look = 0; // the Mac slept, and the chip may have lost its table
        last = wall;
        const double now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) * 1e-9;
        if (now >= look) {
            uint32_t n = 0;
            read = !CGGetDisplayTransferByTable(CGMainDisplayID(), TVK_FOLLOW_ENTRIES, r, g, b, &n) &&
                   tvkFollowTable(r, g, b, n, base);
            look = now + 0.5;
        }
        tvkFadeAim(&fade, night(), now);
        const bool moving = tvkFadeStep(&fade, now);
        if (read) {
            memcpy(next, base, sizeof next);
            tvkNightApply(next, fade.now); // macOS keeps Night Shift out of its table
            if (!have || memcmp(sent, next, sizeof sent)) {
                const kern_return_t result = give(to, next);
                if (!moving) say(next, result); // not every step of a fade
                if (!result) { memcpy(sent, next, sizeof sent); have = 1; }
            }
        }
        rest(moving ? 1.0 / 30 : look - now);
    }
    static const float plain[2] = { 0, 1 };
    tvkFollowTable(plain, plain, plain, 2, next);
    give(to, next);
    IOObjectRelease(to);
    return 0;
}
