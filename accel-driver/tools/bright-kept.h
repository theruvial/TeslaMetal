// What level to start with. The saved file wins; anything odd in it is ignored, and it never restores a dark screen: at
// least one key step (1/16). With no usable file it is the level the panel has now, so that macOS is told that one.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdlib.h>
static float tvkKept(const char *text) {
    char *end;
    const float v = strtof(text, &end);
    if (end == text || (*end && *end != '\n') || !(v >= 0 && v <= 1)) return -1;
    return v < 0.0625f ? 0.0625f : v;
}
static float tvkStart(const char *text, float now) {
    const float kept = tvkKept(text);
    if (kept >= 0) return kept;
    return now > 0 && now <= 1 ? now : -1;
}
