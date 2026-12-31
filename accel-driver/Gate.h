// Shared so the PC exercises the exact comparisons used on both sides of IOKit.
#pragma once
static inline int tvkEqual(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

enum TVKMode { TVKOff, TVKService, TVKMetal };
static inline enum TVKMode tvkMode(int enable, int metal, int off,
                                   int major, int minor, int patch, const char *build) {
    if (off || enable != 1 || major != 21 || minor != 6 || patch != 0 ||
        !tvkEqual(build, "21H1320")) return TVKOff;
    return metal == 1 ? TVKMetal : TVKService;
}

// The screen path is a separate switch. It needs the accelerator itself, and the
// pipe classes to have the sizes our headers were written for.
static inline int tvkPipe(enum TVKMode mode, int arg, int sizesMatch) {
    if (mode == TVKOff || !sizesMatch || (arg != 1 && arg != 2)) return 0;
    return arg;
}

// Our own test programs, by name. WindowServer only while root has switched it
// on for this boot: a bad answer to it costs the whole login session.
static inline int tvkProbeShared(const char *process, int desktop, int sharing) {
    if (sharing==1 && (tvkEqual(process,"firefox") || tvkEqual(process,"patina"))) return 1;
    const char *own = "tvk-metal-";
    const char *at = process;
    if (tvkEqual(process, "tvkaccelprobe")) return 1;
    if (tvkEqual(process, "WindowServer")) return desktop == 1;
    while (at && *own && *at == *own) { ++at; ++own; }
    return at && !*own && *at;
}

static inline int tvkProbe(const char *process, int desktop) {
    return tvkProbeShared(process,desktop,0);
}
