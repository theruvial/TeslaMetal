// Runs as root: copies Night Shift's on/off state and strength out of CoreBrightness' settings, which only root can read,
// into a small file for the login program (follow.c). Public CFPreferences calls. It writes only on a change.
//   tvknightshift UID            for the user with that number
//   tvknightshift UID once       print what it reads and stop (the probe)
// SPDX-License-Identifier: GPL-3.0-only
#include <CoreFoundation/CoreFoundation.h>
#include <membership.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <uuid/uuid.h>
#include "Night.h"

static volatile sig_atomic_t stopping;
static void stop(int signal) { (void)signal; stopping = 1; }

static double number(CFTypeRef v) {
    double d = 0;
    if (!v) return 0;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) return CFBooleanGetValue((CFBooleanRef)v);
    if (CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef)v, kCFNumberDoubleType, &d);
    else if (CFGetTypeID(v) == CFStringGetTypeID()) d = CFStringGetDoubleValue((CFStringRef)v);
    return d;
}

static void read_setting(CFStringRef user, int *on, unsigned *kelvin, int print) {
    const CFStringRef app = CFSTR("com.apple.CoreBrightness");
    *on = 0;
    *kelvin = 0;
    CFPreferencesAppSynchronize(app);
    CFTypeRef all = CFPreferencesCopyAppValue(user, app);
    if (print) { if (all) CFShow(all); else puts("no settings for this user yet"); }
    if (all && CFGetTypeID(all) == CFDictionaryGetTypeID()) {
        CFTypeRef status = CFDictionaryGetValue((CFDictionaryRef)all, CFSTR("CBBlueReductionStatus"));
        if (status && CFGetTypeID(status) == CFDictionaryGetTypeID())
            *on = number(CFDictionaryGetValue((CFDictionaryRef)status, CFSTR("BlueReductionEnabled"))) != 0;
        const double k = number(CFDictionaryGetValue((CFDictionaryRef)all, CFSTR("CBBlueLightReductionCCTTargetRaw")));
        *kelvin = k >= 1000 && k <= 25000 ? (unsigned)(k + 0.5) : 4100; // on with no strength saved: the middle
    }
    if (all) CFRelease(all);
}

static void put(int on, unsigned kelvin) {
    FILE *f = fopen(TVK_NIGHT_FILE ".new", "w");
    if (!f) return;
    fprintf(f, "%d %u\n", on, kelvin);
    fchmod(fileno(f), 0644);
    fclose(f);
    rename(TVK_NIGHT_FILE ".new", TVK_NIGHT_FILE);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s UID [once]\n", argv[0]); return 2; }
    uuid_t id;
    uuid_string_t text;
    if (mbr_uid_to_uuid((uid_t)strtoul(argv[1], 0, 10), id)) { fprintf(stderr, "no such user\n"); return 2; }
    uuid_unparse_upper(id, text);
    CFStringRef user = CFStringCreateWithFormat(NULL, NULL, CFSTR("CBUser-%s"), text);
    int on, was = -1;
    unsigned kelvin, last = 0;
    if (argc > 2) {
        read_setting(user, &on, &kelvin, 1);
        printf("read: on %d, %u K\n", on, kelvin);
        return 0;
    }
    signal(SIGTERM, stop);
    mkdir("/Library/TVK", 0755);
    unsigned quick = 0; // looks left at the fast pace, after a change: a slider being dragged
    while (!stopping) {
        read_setting(user, &on, &kelvin, 0);
        if (on != was || kelvin != last) { put(on, kelvin); was = on; last = kelvin; quick = 100; }
        if (quick) --quick;
        usleep(quick ? 50000 : 250000);
    }
    unlink(TVK_NIGHT_FILE);
    return 0;
}
