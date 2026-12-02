/*
 * AmityLink launcher -- local slot state (AMITY.STA).
 * Target: Windows 95 / AMD Am5x86, ANSI C (Visual C++ 6.0), ASCII.
 */
#ifndef AMITY_STATE_H
#define AMITY_STATE_H

#include "launcher.h"

typedef struct {
    char active;    /* 'A' or 'B': slot the loader starts */
    char lastgood;  /* 'A' or 'B': last slot that confirmed readiness */
    long ver_a;     /* client version installed in slot A, 0 = unknown */
    long ver_b;     /* client version installed in slot B, 0 = unknown */
} LauncherState;

void state_defaults(LauncherState *st);

/* Returns 1 on success. Missing file -> defaults (still returns 1).
   Malformed file -> 0 (caller resets to defaults). */
int state_load(const char *dir, LauncherState *out);

/* Writes through AMITY.ST1 + rename so an interrupted write never leaves a
   half-written AMITY.STA. Returns 1 on success. */
int state_save(const char *dir, const LauncherState *st);

#endif /* AMITY_STATE_H */
