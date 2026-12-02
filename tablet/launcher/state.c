/*
 * AmityLink launcher -- local slot state (AMITY.STA).
 *
 * Format: one KEY=VALUE per line, CRLF or LF, ASCII. Recognized keys:
 *   ACTIVE=<A|B>   LASTGOOD=<A|B>   VERA=<dec>   VERB=<dec>
 * Unknown keys are ignored (forward compatibility). A malformed value for a
 * known key makes the whole file corrupt and the loader resets to defaults.
 */
#include "state.h"
#include <stdlib.h>

void state_defaults(LauncherState *st)
{
    st->active = L_SLOT_A;
    st->lastgood = L_SLOT_A;
    st->ver_a = 0;
    st->ver_b = 0;
}

/* Parse a decimal 0..2147483647; returns -1 on invalid or overflow. */
static long parse_dec(const char *s)
{
    long v = 0;
    if (!s || !*s) return -1;
    for (; *s; s++) {
        int c = *s;
        if (c < '0' || c > '9') return -1;
        if (v > (0x7FFFFFFFL - (c - '0')) / 10) return -1;
        v = v * 10 + (c - '0');
    }
    return v;
}

int state_load(const char *dir, LauncherState *out)
{
    char path[MAX_PATH];
    char buf[640];
    FILE *f;
    size_t got;
    char active = 0, lastgood = 0;
    long va = 0, vb = 0;
    char *p;

    make_path(path, sizeof(path), dir, L_FILE_STATE);
    if (!path_exists(path)) {
        state_defaults(out);
        return 1;
    }
    f = fopen(path, "rb");
    if (!f) return 0;
    got = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[got] = '\0';

    p = buf;
    while (*p) {
        char *nl = strchr(p, '\n');
        char *line, *eq;
        size_t len;
        if (nl) *nl = '\0';
        line = p;
        len = strlen(line);
        while (len > 0 && line[len - 1] == '\r') line[--len] = '\0';
        if (*line) {
            eq = strchr(line, '=');
            if (eq && eq > line) {
                char *key = line;
                char *val = eq + 1;
                *eq = '\0';
                if (strcmp(key, "ACTIVE") == 0) {
                    if (val[0] == L_SLOT_A || val[0] == L_SLOT_B) {
                        if (val[1] == '\0') active = val[0];
                        else return 0;
                    } else return 0;
                } else if (strcmp(key, "LASTGOOD") == 0) {
                    if (val[0] == L_SLOT_A || val[0] == L_SLOT_B) {
                        if (val[1] == '\0') lastgood = val[0];
                        else return 0;
                    } else return 0;
                } else if (strcmp(key, "VERA") == 0) {
                    long v = parse_dec(val);
                    if (v < 0) return 0;
                    va = v;
                } else if (strcmp(key, "VERB") == 0) {
                    long v = parse_dec(val);
                    if (v < 0) return 0;
                    vb = v;
                }
                /* unknown key: ignored */
            } else {
                return 0; /* malformed line */
            }
        }
        p = nl ? nl + 1 : p + strlen(p);
    }

    if (!active || !lastgood) return 0;
    out->active = active;
    out->lastgood = lastgood;
    out->ver_a = va;
    out->ver_b = vb;
    return 1;
}

int state_save(const char *dir, const LauncherState *st)
{
    char path[MAX_PATH], tmp[MAX_PATH];
    FILE *f;

    make_path(path, sizeof(path), dir, L_FILE_STATE);
    make_path(tmp, sizeof(tmp), dir, L_FILE_STATE_TMP);

    f = fopen(tmp, "wb");
    if (!f) return 0;
    fprintf(f, "ACTIVE=%c\r\nLASTGOOD=%c\r\nVERA=%ld\r\nVERB=%ld\r\n",
            st->active, st->lastgood, st->ver_a, st->ver_b);
    if (fclose(f) != 0) return 0;

    remove_path(path);
    if (!MoveFileA(tmp, path)) return 0;
    return 1;
}
