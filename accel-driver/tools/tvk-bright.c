// Keeps the chosen brightness over a restart. Why (2026-12-31): the owner set full brightness, restarted and got 182 of 255.
// That is the level the test Mac's firmware sets at every start (0x5e8 of 0xb98), and macOS did not put theirs back. The Displays
// slider was also drawn full while the level was 0.714, so the value is set through the call macOS's own slider uses, which
// (inferred, not yet seen) tells macOS the number too. It is a private call, declared as open-source tools declare it
// (Hammerspoon, extensions/brightness/libbrightness.m); without it the public IOKit one is used.
// Sets once when the person logs in. Then it looks every five seconds and saves a new level that has stayed the same for
// two looks. It used to save when macOS stopped it: on 2026-12-31 a restart from 0.60 came back at full, because nothing
// was saved, and after a WindowServer crash it had saved full. So the end of a session is never trusted.
// Runs as a LaunchAgent (org.thea.tvkbright.plist), installed by bright-install.sh.
// Build: clang -framework IOKit -framework CoreFoundation -framework CoreGraphics tools/tvk-bright.c -o tvk-bright
// SPDX-License-Identifier: GPL-3.0-only
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/graphics/IOGraphicsLib.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "bright-kept.h"

// The first display that has a brightness. Returns 0 if none has.
static int parameter(float *value, int set) {
    io_iterator_t it;
    io_service_t s;
    int done = 0;
    if (IOServiceGetMatchingServices(0, IOServiceMatching("IODisplayConnect"), &it)) return 0;
    while ((s = IOIteratorNext(it))) {
        if (!done) {
            const IOReturn r = set ? IODisplaySetFloatParameter(s, 0, CFSTR(kIODisplayBrightnessKey), *value)
                                   : IODisplayGetFloatParameter(s, 0, CFSTR(kIODisplayBrightnessKey), value);
            done = r == kIOReturnSuccess;
        }
        IOObjectRelease(s);
    }
    IOObjectRelease(it);
    return done;
}

// macOS's slider and the display parameter are two scales: with Night Shift on, slider 0.60 was parameter 0.898 on the test
// Mac (2026-12-31). So one of them is used for everything, and the saved number always belongs to that one.
static int (*slider_set)(CGDirectDisplayID, float);
static int (*slider_get)(CGDirectDisplayID, float *);
static void find_slider(void) {
    void *services = dlopen("/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices", RTLD_LAZY);
    if (!services) return;
    *(void **)&slider_set = dlsym(services, "DisplayServicesSetBrightness");
    *(void **)&slider_get = dlsym(services, "DisplayServicesGetBrightness");
    if (!slider_set || !slider_get) slider_set = 0, slider_get = 0;
}
static int level(float *value, int set) {
    if (!slider_get) return parameter(value, set);
    return !(set ? slider_set(CGMainDisplayID(), *value) : slider_get(CGMainDisplayID(), value));
}

int main(void) {
    const char *home = getenv("HOME");
    char path[1024], next[1040], text[32] = "";
    if (!home || snprintf(path, sizeof path, "%s/Library/Preferences/tvk-brightness", home) >= (int)sizeof path) return 1;
    snprintf(next, sizeof next, "%s.new", path);
    FILE *f = fopen(path, "r");
    if (f) {
        if (!fgets(text, sizeof text, f)) text[0] = 0;
        fclose(f);
    }

    // The display arrives some seconds after the login. Then give macOS's own brightness service time to settle.
    float now = -1;
    find_slider();
    for (int i = 0; i < 60 && !level(&now, 0); ++i) sleep(1);
    sleep(5);
    if (!level(&now, 0)) now = -1;
    const float start = tvkStart(text, now);
    if (start >= 0) level((float[]){ start }, 1);

    float saved = -1, before = -1;
    for (;;) {
        sleep(5);
        if (!level(&now, 0)) { before = -1; continue; }
        if (now == before && now != saved && (f = fopen(next, "w"))) {
            fprintf(f, "%.4f\n", now);
            if (!fclose(f) && !rename(next, path)) saved = now;
        }
        before = now;
    }
}
