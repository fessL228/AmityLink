#include <windows.h>
#include <winsock.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <io.h>
#include "file_transfer.h"
#include "sha256.h"

/* ================================================================== */
/* Timeouts (ms)                                                      */
/* ================================================================== */
#define FT_CONNECT_MS    5000
#define FT_REPLY_MS      5000
#define FT_STREAM_IDLE_MS 10000   /* no byte on the wire for 10 s -> abort */
#define FT_TOTAL_MS      180000   /* hard cap for one session */
#define FT_CHECKPOINT_B  524288   /* verified prefix checkpoint every 512 KiB */
#define FT_SLACK_B       65536    /* free-space margin above the file size */
#define FT_PART_AGE_SEC  21600    /* default .PAR expiry: 6 hours */
#define FT_HASH_STEP_B   65536    /* bounded background hashing per tick */
#define FT_STREAM_STEP_B 65536    /* max stream bytes processed per tick */

/* ================================================================== */
/* CP1251 texts (hex escapes keep the sources ASCII/encoding-neutral) */
/* ================================================================== */
static const char *T_CONNECT = "\xEF\xEE\xE4\xEA\xEB\xFE\xF7\xE5\xED\xE8\xE5";
static const char *T_QUERY   = "\xE7\xE0\xEF\xF0\xEE\xF1";
static const char *T_REPLY   = "\xEE\xF2\xE2\xE5\xF2 \xF5\xEE\xF1\xF2\xE0";
static const char *T_RECV    = "\xEF\xF0\xE8\xB8\xEC \xF4\xE0\xE9\xEB\xE0";
static const char *T_SEND    = "\xEE\xF2\xEF\xF0\xE0\xE2\xEA\xE0";
static const char *T_DONE    = "\xE3\xEE\xF2\xEE\xE2\xEE";
static const char *T_HASH    = "\xEF\xF0\xEE\xE2\xE5\xF0\xEA\xE0";
static const char *E_PREF    = "\xEE\xF8\xE8\xE1\xEA\xE0\x3A\x20";
static const char *E_BUSY    = "\xEF\xE5\xF0\xE5\xE4\xE0\xF7\xE0 \xE7\xE0\xED\xFF\xF2\xE0";
static const char *E_TOOBIG  = "\xF4\xE0\xE9\xEB \xF1\xEB\xE8\xF8\xEA\xEE\xEC \xE1\xEE\xEB\xFC\xF8\xEE\xE9";
static const char *E_NAME    = "\xED\xE5\xE4\xEE\xEF\xF3\xF1\xF2\xE8\xEC\xEE\xE5 \xE8\xEC\xFF";
static const char *E_DISK    = "\xED\xE5\xF2 \xEC\xE5\xF1\xF2\xE0 \xED\xE0 \xE4\xE8\xF1\xEA\xE5";
static const char *E_NONAME  = "\xED\xE5\xF2 \xF1\xE2\xEE\xE1\xEE\xE4\xED\xEE\xE3\xEE \xE8\xEC\xE5\xED\xE8";
static const char *E_NET     = "\xEE\xF8\xE8\xE1\xEA\xE0 \xF1\xE5\xF2\xE8";
static const char *E_TIMEOUT = "\xF2\xE0\xE9\xEC\xE0\xF3\xF2";
static const char *E_CLOSED  = "\xF1\xEE\xE5\xE4\xE8\xED\xE5\xED\xE8\xE5 \xE7\xE0\xEA\xF0\xFB\xF2\xEE";
static const char *E_REPLY   = "\xEE\xF2\xE2\xE5\xF2 \xF5\xEE\xF1\xF2\xE0 \xEF\xEE\xE2\xF0\xE5\xE6\xE4\xB8\xED";
static const char *E_SIZE    = "\xF0\xE0\xE7\xEC\xE5\xF0 \xED\xE5 \xF1\xEE\xE2\xEF\xE0\xEB";
static const char *E_HASH    = "\xF5\xE5\xF8 \xED\xE5 \xF1\xEE\xE2\xEF\xE0\xEB";
static const char *E_CHANGED = "\xF4\xE0\xE9\xEB \xE8\xE7\xEC\xE5\xED\xE8\xEB\xF1\xFF";
static const char *E_HOSTREF = "\xF5\xEE\xF1\xF2 \xEE\xF2\xEA\xE0\xE7\xE0\xEB\x3A\x20";
static const char *E_IP      = "\xED\xE5\xE2\xE5\xF0\xED\xFB\xE9 \xE0\xE4\xF0\xE5\xF1 \xF5\xEE\xF1\xF2\xE0";
static const char *E_TOKEN   = "\xED\xE5\xE2\xE5\xF0\xED\xFB\xE9 \xF2\xEE\xEA\xE5\xED";
static const char *E_LONGLINE = "\xF1\xEB\xE8\xF8\xEA\xEE\xEC \xE4\xEB\xE8\xED\xED\xFB\xE9 \xEE\xF2\xE2\xE5\xF2";
static const char *E_NOFILE  = "\xF4\xE0\xE9\xEB \xED\xE5 \xED\xE0\xE9\xE4\xE5\xED";
static const char *E_NOUPD   = "\xEE\xF2\xEF\xF0\xE0\xE2\xEA\xE0 \xEE\xE1\xED\xEE\xE2\xEB\xE5\xED\xE8\xE9 \xE7\xE0\xEF\xF0\xE5\xF9\xE5\xED\xE0";
static const char *E_EMPTYUP = "\xEE\xE1\xED\xEE\xE2\xEB\xE5\xED\xE8\xE5 \xED\xE5 \xEC\xEE\xE6\xE5\xF2 \xE1\xFB\xF2\xFC \xEF\xF3\xF1\xF2\xFB\xEC";
static const char *E_DIR     = "\xED\xE5\xE2\xE5\xF0\xED\xE0\xFF \xEF\xE0\xEF\xEA\xE0";
static const char *E_WSA     = "\xED\xE5\xF2 Winsock";

/* ================================================================== */
/* Session state                                                      */
/* ================================================================== */
/* Sub-phases: 0 connect, 1 send header, 2 read reply, 3 stream, 4 final,
 * 5 background verification hash. */
enum { PH_CONNECT = 0, PH_SENDHEAD = 1, PH_REPLY = 2, PH_STREAM = 3, PH_FINAL = 4,
       PH_HASH = 5 };

static AmityFtMeta sMeta;
static char   sIp[24];
static int    sPort;
static int    sState;              /* AMITY_FT_STATE_* */
static int    sPhase;
static SOCKET sSock = INVALID_SOCKET;
static DWORD  sPhaseTick;
static DWORD  sLastIo;
static DWORD  sDeadline;

static char   sErrBuf[160];
static char   sStatusBuf[40];
static char   sPartPath[MAX_PATH];   /* .PAR temporary file */
static char   sInfPath[MAX_PATH];    /* .INF sidecar */
static char   sFinalPath[MAX_PATH];  /* published path */
static char   sSrcPath[MAX_PATH];    /* PUT source */
static char   sFull83[16];           /* sanitized 8.3 final name (FILE) */
static int    sFreshParts;           /* part+inf created by this session */

static FILE  *sFile;                 /* .PAR (GET) or source (PUT) */
static AmitySha256Ctx sSha;
static AmitySha256Ctx sSafeCtx;      /* last verified checkpoint */
static unsigned long sSafeLen;       /* part length at the checkpoint */
static unsigned long sOffset;        /* resumed offset (GET) / host offset (PUT) */
static unsigned long sDone;          /* bytes done (progress) */
static unsigned long sRemain;        /* bytes left in the stream */
static unsigned long sTotal;
static int           sChunkLen;      /* PUT: size of the chunk in flight */

static char   sOut[AMITY_FT_BUF];    /* outbound pending bytes */
static int    sOutLen;
static int    sOutPos;

static char   sPend[AMITY_FT_BUF * 2]; /* inbound pending (partial line + a full stream read) */
static int    sPendLen;

/* Background verification hash (PH_HASH): PUT source or GET part prefix. */
static FILE  *sHashFile;
static AmitySha256Ctx sHashCtx;
static char   sHashExpected[AMITY_FT_HASH_MAX + 1];
static unsigned long sHashLeft;     /* bytes still to hash */
static unsigned long sHashDone;     /* bytes hashed (running-hash checkpoint) */
static int    sHashMode;            /* 0 PUT, 1 GET complete, 2 GET resume, 3 GET torn */
static int    sHashBuildRunning;    /* GET: feed sSha/sSafeCtx while verifying */
static unsigned char sHashBuf[FT_HASH_STEP_B];

/* ================================================================== */
/* Small utilities                                                    */
/* ================================================================== */

static void set_str(char *dst, int cap, const char *src)
{
    int n;
    if (!dst || cap <= 0) return;
    n = (int)strlen(src);
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

/* Append to amity.log next to the EXE (same convention as net.cpp). */
static void ft_log(const char *event, int code)
{
    char dir[MAX_PATH];
    char path[MAX_PATH];
    SYSTEMTIME st;
    FILE *f;
    int i, n;

    n = (int)GetModuleFileNameA(NULL, dir, (DWORD)sizeof dir);
    if (n <= 0 || n >= (int)sizeof dir) return;
    for (i = n - 1; i >= 0; i--)
        if (dir[i] == '\\' || dir[i] == '/') break;
    if (i < 0) return;
    i++;                                  /* dir part incl. trailing '\' */
    if (i + 10 > (int)sizeof path) return;   /* "amity.log" + NUL = 10 */
    memcpy(path, dir, (size_t)i);
    strcpy(path + i, "amity.log");

    f = fopen(path, "a");
    if (!f) return;
    GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d ft ",
            (int)st.wYear, (int)st.wMonth, (int)st.wDay,
            (int)st.wHour, (int)st.wMinute, (int)st.wSecond);
    fputs(event, f);
    if (code) fprintf(f, " code=%d", code);
    fputc('\n', f);
    fclose(f);
}

static void set_status(const char *s)
{
    set_str(sStatusBuf, (int)sizeof sStatusBuf, s);
}

static void set_error(const char *text)
{
    int p;
    p = (int)strlen(E_PREF);
    if (p > (int)sizeof sErrBuf - 1) p = (int)sizeof sErrBuf - 1;
    memcpy(sErrBuf, E_PREF, (size_t)p);
    set_str(sErrBuf + p, (int)sizeof sErrBuf - p, text);
}

/* Lowercase hex string check: exactly want chars from [0-9a-fA-F]. */
static int is_hex_n(const char *s, int want)
{
    int i;
    char c;
    if (!s || (int)strlen(s) != want) return 0;
    for (i = 0; i < want; i++) {
        c = s[i];
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f') &&
            !(c >= 'A' && c <= 'F')) return 0;
    }
    return 1;
}

static void hex_lower(char *s)
{
    int i;
    for (i = 0; s[i]; i++)
        if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] - 'A' + 'a');
}

/* Split "base.ext" at the last dot: base[0..] without dot, ext after dot
 * (ext may be empty). Both buffers up to 16 bytes. */
static void split83(const char *full83, char *base, int baseCap, char *ext, int extCap)
{
    int n, dot;
    n = (int)strlen(full83);
    dot = -1;
    {
        int i;
        for (i = n - 1; i >= 0; i--) {
            if (full83[i] == '.') { dot = i; break; }
        }
    }
    if (dot > 0) {
        set_str(base, baseCap, full83);
        base[dot] = 0;
        set_str(ext, extCap, full83 + dot + 1);
    } else {
        set_str(base, baseCap, full83);
        if (extCap > 0) ext[0] = 0;
    }
}

/* Build "base~N" (N=0 -> plain base) fitting into 8 characters. */
static void variant_name(const char *base, int n, char *out, int cap)
{
    int nb, digits, room, i;
    if (n <= 0) {
        set_str(out, cap, base);
        return;
    }
    digits = 1;
    {
        int t = n;
        while (t >= 10) { digits++; t /= 10; }
    }
    room = 8 - digits - 1;          /* "~N" takes digits+1 */
    if (room < 1) room = 1;
    nb = (int)strlen(base);
    if (nb > room) nb = room;
    i = 0;
    while (i < nb && i < cap - 1) out[i++] = base[i];
    if (i < cap - 1) out[i++] = '~';
    {
        char num[8];
        int j;
        sprintf(num, "%d", n);
        for (j = 0; num[j] && i < cap - 1; j++) out[i++] = num[j];
    }
    out[i] = 0;
}

/* Absolute path of dir (resolves relative ones); 1 = ok. */
static int dir_absolute(const char *dir, char *out, int cap)
{
    char full[MAX_PATH];
    if (!dir || !dir[0]) return 0;
    if (!GetFullPathNameA(dir, (DWORD)sizeof full, full, NULL)) return 0;
    if ((int)strlen(full) + 2 >= cap) return 0;
    strcpy(out, full);
    if (out[strlen(out) - 1] != '\\') strcat(out, "\\");
    return 1;
}

static int join_path(char *out, int cap, const char *dirEndSlash, const char *name)
{
    if ((int)strlen(dirEndSlash) + (int)strlen(name) + 1 > cap) return 0;
    strcpy(out, dirEndSlash);
    strcat(out, name);
    return 1;
}

static int file_exists(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return (a != 0xFFFFFFFF) ? 1 : 0;
}

/* ================================================================== */
/* Names: 8.3 sanitize, collision variants, part ownership            */
/* ================================================================== */

int ft_sanitize_name(const char *raw, char *out83, int cap)
{
    static const char *devices[] = {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5",
        "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5",
        "LPT6", "LPT7", "LPT8", "LPT9", NULL
    };
    char base[AMITY_FT_NAME_MAX + 1];
    char ext[16];
    char out[16];
    int n, i, di, si, de;
    char c;

    if (!raw || !out83 || cap <= 0) return 0;
    if (!raw[0]) return 0;
    if (strcmp(raw, ".") == 0 || strcmp(raw, "..") == 0) return 0;

    /* Copy raw bytes, reject path/unsafe characters. */
    n = 0;
    while (raw[n] && n < AMITY_FT_NAME_MAX) {
        c = raw[n];
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || c < 0x20)
            return 0;
        base[n++] = c;
    }
    base[n] = 0;
    if (n == 0) return 0;

    /* Trim trailing spaces and dots (Windows ignores them). */
    while (n > 0 && (base[n - 1] == ' ' || base[n - 1] == '.')) base[--n] = 0;
    if (n == 0) return 0;

    /* Split into base / extension at the last dot. */
    di = -1;
    for (i = n - 1; i >= 0; i--) {
        if (base[i] == '.') { di = i; break; }
    }
    if (di > 0) {
        set_str(ext, (int)sizeof ext, base + di + 1);
        base[di] = 0;
    } else {
        ext[0] = 0;
    }

    /* Reject reserved device names (also with extension). */
    {
        int j;
        for (j = 0; devices[j]; j++) {
            if (stricmp(devices[j], base) == 0) return 0;
        }
    }

    /* Fold to an 8.3-safe short name. */
    si = 0;
    for (i = 0; base[i] && si < 8; i++) {
        c = base[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == '~' || c == '$' ||
              c == '!' || c == '#' || c == '%' || c == '&' ||
              c == '(' || c == ')' || c == '\'' || c == '@' || c == '^'))
            c = '_';
        out[si++] = c;
    }
    if (si == 0) { out[si++] = 'F'; out[si++] = 'I'; out[si++] = 'L'; out[si++] = 'E'; }
    if (ext[0]) {
        de = 0;
        if (si < (int)sizeof out - 1) out[si++] = '.';
        for (i = 0; ext[i] && de < 3; i++) {
            c = ext[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '_' || c == '-' || c == '~' || c == '$'))
                c = '_';
            out[si++] = c;
            de++;
        }
    }
    out[si] = 0;
    set_str(out83, cap, out);
    return 1;
}

/* ================================================================== */
/* .INF sidecar: "token\r\nsize\r\noffset\r\nprefixSha64\r\n"          */
/* Marks the .PAR as ours and records the last verified offset/hash.   */
/* ================================================================== */

static void inf_write(const char *infPath, const char *token, unsigned long size,
                      unsigned long offset, const char *prefixSha)
{
    FILE *f = fopen(infPath, "wb");
    if (!f) return;
    fprintf(f, "%s\r\n%lu\r\n%lu\r\n%s\r\n", token, size, offset, prefixSha);
    fclose(f);
}

/* 1 = sidecar read ok and consistent with (size); *offset and *prefixSha
 * are filled. 0 = missing/illegible/inconsistent. */
static int inf_read(const char *infPath, char *tokOut, int tokCap,
                    unsigned long *sizeOut, unsigned long *offsetOut,
                    char *prefixShaOut, int shaCap)
{
    FILE *f;
    char line[80];

    if (!file_exists(infPath)) return 0;
    f = fopen(infPath, "rb");
    if (!f) return 0;
    if (!fgets(line, (int)sizeof line, f)) { fclose(f); return 0; }
    set_str(tokOut, tokCap, line);
    {
        int n = (int)strlen(tokOut);
        while (n > 0 && (tokOut[n - 1] == '\r' || tokOut[n - 1] == '\n')) tokOut[--n] = 0;
    }
    if (!fgets(line, (int)sizeof line, f)) { fclose(f); return 0; }
    *sizeOut = strtoul(line, NULL, 10);
    if (!fgets(line, (int)sizeof line, f)) { fclose(f); return 0; }
    *offsetOut = strtoul(line, NULL, 10);
    if (!fgets(line, (int)sizeof line, f)) { fclose(f); return 0; }
    set_str(prefixShaOut, shaCap, line);
    {
        int n = (int)strlen(prefixShaOut);
        while (n > 0 && (prefixShaOut[n - 1] == '\r' || prefixShaOut[n - 1] == '\n'))
            prefixShaOut[--n] = 0;
    }
    fclose(f);
    if (!is_hex_n(prefixShaOut, AMITY_FT_HASH_MAX)) return 0;
    if (*offsetOut > *sizeOut) return 0;
    return 1;
}

static int inf_read_token(const char *infPath, char *tokOut, int tokCap)
{
    unsigned long sz, off;
    char sha[AMITY_FT_HASH_MAX + 1];
    return inf_read(infPath, tokOut, tokCap, &sz, &off, sha, (int)sizeof sha);
}

/* .PAR/.INF pair for (base, token): variant N=0..999. mode=1: locate the
 * existing pair owned by token; mode=2: reserve the first free pair.
 * Returns 1 with partPath/infPath, 0 = no slot. */
static int locate_part(const char *dir, const char *base, const char *token,
                       char *partOut, int partCap, char *infOut, int infCap,
                       int mode)
{
    char vname[16];
    char part[MAX_PATH];
    char inf[MAX_PATH];
    int n;
    char tok[33];

    for (n = 0; n < 1000; n++) {
        variant_name(base, n, vname, (int)sizeof vname);
        strcat(vname, ".PAR");
        if (!join_path(part, (int)sizeof part, dir, vname)) return 0;
        set_str(inf, (int)sizeof inf, part);
        {
            int ln = (int)strlen(inf);
            if (ln > 4) {
                inf[ln - 4] = 0;            /* strip ".PAR" */
                strcat(inf, ".INF");
            }
        }
        if (mode == 1) {
            /* Existing pair owned by this token? */
            if (!file_exists(part)) continue;
            if (!file_exists(inf)) continue;
            if (!inf_read_token(inf, tok, (int)sizeof tok)) continue;
            if (strcmp(tok, token) != 0) continue;
            set_str(partOut, partCap, part);
            set_str(infOut, infCap, inf);
            return 1;
        }
        /* Reserve the first slot free of both files. */
        if (file_exists(part) || file_exists(inf)) continue;
        set_str(partOut, partCap, part);
        set_str(infOut, infCap, inf);
        return 1;
    }
    return 0;
}

/* ================================================================== */
/* Disk space                                                         */
/* ================================================================== */

static int disk_free(const char *dir, unsigned __int64 *freeBytes)
{
    char root[4];
    DWORD spc, bps, freeCl, totCl;
    int i;

    *freeBytes = 0;
    if (!dir || !dir[0]) return 0;
    i = 0;
    while (dir[i] && dir[i] != ':' && i < 4) i++;
    if (dir[i] != ':') return 0;
    root[0] = dir[0];
    root[1] = ':';
    root[2] = '\\';
    root[3] = 0;
    if (!GetDiskFreeSpaceA(root, &spc, &bps, &freeCl, &totCl)) return 0;
    *freeBytes = (unsigned __int64)freeCl * spc * bps;
    return 1;
}

int ft_disk_ok(const char *dir, unsigned long needBytes)
{
    unsigned __int64 freeB;

    if (!dir || !dir[0]) return 0;
    if (!disk_free(dir, &freeB)) return 0;
    if (freeB < (unsigned __int64)needBytes + FT_SLACK_B) return 0;
    return 1;
}

/* ================================================================== */
/* Part-file probe: what does the .PAR/.INF pair say?                 */
/* ================================================================== */

/* Hash of the first len bytes of partPath into prefixSha65. 1 = ok. */
static int hash_prefix(const char *partPath, unsigned long len, char *prefixSha65)
{
    AmitySha256Ctx ctx;
    unsigned char buf[AMITY_FT_BUF];
    unsigned char digest[32];
    FILE *f;
    unsigned long left, n;

    f = fopen(partPath, "rb");
    if (!f) return 0;
    amity_sha256_init(&ctx);
    left = len;
    while (left > 0) {
        n = (unsigned long)fread(buf, 1, left < (unsigned long)sizeof buf ?
                                 left : (unsigned long)sizeof buf, f);
        if (n == 0) { fclose(f); return 0; }
        amity_sha256_update(&ctx, buf, n);
        left -= n;
    }
    fclose(f);
    amity_sha256_final(&ctx, digest);
    amity_sha256_hex(digest, prefixSha65);
    return 1;
}

/* Length of a file in bytes; 0 on error (callers treat 0 as missing). */
static unsigned long file_len(const char *path)
{
    HANDLE h;
    DWORD hi = 0, lo;

    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    lo = GetFileSize(h, &hi);
    CloseHandle(h);
    if (hi != 0) return 0;               /* > 4 GiB: out of scope anyway */
    return (unsigned long)lo;
}

/* Cheap probe: locate and read the sidecar, no hashing. Returns:
 * 0 = no owned part (fresh start); 2 = owned but hopeless (caller deletes
 * and restarts); 1 = owned, verification of the prefix needed. On 1:
 * *offOut = verified offset, *plenOut = part length,
 * *prefixShaOut = verified prefix hash ("" when the whole part must be
 * checked against the offered file hash). */
static int probe_cheap(const char *dir, const char *base, const AmityFtMeta *m,
                       char *partOut, int partCap, char *infOut, int infCap,
                       unsigned long *offOut, unsigned long *plenOut,
                       char *prefixShaOut, int shaCap)
{
    char part[MAX_PATH];
    char inf[MAX_PATH];
    char tok[AMITY_FT_TOKEN_MAX + 1];
    char prefixSha[AMITY_FT_HASH_MAX + 1];
    unsigned long sz, off, plen;

    if (!locate_part(dir, base, m->token, part, (int)sizeof part,
                     inf, (int)sizeof inf, 1))
        return 0;
    set_str(partOut, partCap, part);
    set_str(infOut, infCap, inf);

    if (!inf_read(inf, tok, (int)sizeof tok, &sz, &off, prefixSha,
                  (int)sizeof prefixSha))
        return 2;                     /* our inf is corrupt -> restart */
    if (strcmp(tok, m->token) != 0 || sz != m->size)
        return 2;

    if (!file_exists(part)) return 2; /* part vanished -> restart */
    plen = file_len(part);            /* 0 is a genuine empty part now */
    if (plen < off) return 2;         /* torn write before the sidecar */
    *offOut = off;
    *plenOut = plen;
    set_str(prefixShaOut, shaCap, prefixSha);
    return 1;
}

/* Probe the pair that locate_part(..., mode=1) would find. Returns:
 * 0 = no owned part; 1 = resume at *offset; 2 = owned but bad (caller
 * deletes); 3 = complete and hash-verified (publish without network).
 * Synchronous: hashes up to 16 MiB here, so the UI should call it
 * sparingly (the session start itself verifies in bounded background
 * steps instead). */
static int probe_part(const char *dir, const char *base, const AmityFtMeta *m,
                      char *partOut, int partCap, char *infOut, int infCap,
                      unsigned long *offsetOut)
{
    char prefixSha[AMITY_FT_HASH_MAX + 1];
    char full[AMITY_FT_HASH_MAX + 1];
    unsigned long off, plen;
    int rc;

    *offsetOut = 0;
    rc = probe_cheap(dir, base, m, partOut, partCap, infOut, infCap,
                     &off, &plen, prefixSha, (int)sizeof prefixSha);
    if (rc == 0 || rc == 2) return rc;

    if (off == plen && off == m->size) {
        /* Complete: verify the whole part against the offered hash. */
        if (!hash_prefix(partOut, plen, full)) return 2;
        hex_lower(full);
        if (strcmp(full, m->sha256) != 0) return 2;
        *offsetOut = m->size;
        return 3;
    }

    /* Prefix check first (the part is longer than the sidecar or equal). */
    if (!hash_prefix(partOut, off, full)) return 2;
    hex_lower(full);
    if (strcmp(full, prefixSha) != 0) return 2;
    if (plen > off) {
        /* Torn tail after the verified prefix: truncate it back. */
        FILE *f = fopen(partOut, "r+b");
        if (!f) return 2;
        if (_chsize(_fileno(f), (long)off) != 0) { fclose(f); return 2; }
        fclose(f);
    }
    *offsetOut = off;
    return 1;
}

int ft_part_state(const char *dir, const char *base, const char *token,
                  unsigned long size, const char *sha256Hex,
                  unsigned long *offsetOut)
{
    AmityFtMeta m;
    char part[MAX_PATH];
    char inf[MAX_PATH];
    int rc;

    if (!dir || !base || !token || !sha256Hex || !offsetOut) return 0;
    memset(&m, 0, sizeof m);
    m.size = size;
    set_str(m.token, (int)sizeof m.token, token);
    set_str(m.sha256, (int)sizeof m.sha256, sha256Hex);
    hex_lower(m.sha256);
    rc = probe_part(dir, base, &m, part, (int)sizeof part, inf, (int)sizeof inf,
                    offsetOut);
    return rc;
}

/* ================================================================== */
/* Metadata validation                                                */
/* ================================================================== */

int ft_meta_valid(const AmityFtMeta *m, char *err, int errCap)
{
    char out83[16];
    AmityFtMeta t;

    if (!m) {
        if (err && errCap > 0) set_str(err, errCap, E_BUSY);
        return 0;
    }
    if (m->kind != AMITY_FT_KIND_FILE && m->kind != AMITY_FT_KIND_UPDATE) {
        if (err && errCap > 0) set_str(err, errCap, E_NAME);
        return 0;
    }
    if (m->size > AMITY_FT_MAX_SIZE) {
        if (err && errCap > 0) set_str(err, errCap, E_TOOBIG);
        return 0;
    }
    if (m->kind == AMITY_FT_KIND_UPDATE && m->size < 1) {
        if (err && errCap > 0) set_str(err, errCap, E_EMPTYUP);
        return 0;
    }
    t = *m;
    hex_lower(t.sha256);
    hex_lower(t.token);
    if (!is_hex_n(t.sha256, AMITY_FT_HASH_MAX)) {
        if (err && errCap > 0) set_str(err, errCap, E_HASH);
        return 0;
    }
    if (!is_hex_n(t.token, AMITY_FT_TOKEN_MAX)) {
        if (err && errCap > 0) set_str(err, errCap, E_TOKEN);
        return 0;
    }
    if (!m->destDir[0]) {
        if (err && errCap > 0) set_str(err, errCap, E_DIR);
        return 0;
    }
    if (m->kind == AMITY_FT_KIND_UPDATE) {
        if (m->finalName[0] && !ft_sanitize_name(m->finalName, out83,
                                                 (int)sizeof out83)) {
            if (err && errCap > 0) set_str(err, errCap, E_NAME);
            return 0;
        }
    } else {
        if (!m->name[0] || !ft_sanitize_name(m->name, out83, (int)sizeof out83)) {
            if (err && errCap > 0) set_str(err, errCap, E_NAME);
            return 0;
        }
    }
    return 1;
}

/* ================================================================== */
/* Cleanup of expired .PAR/.INF pairs (transfer artifacts only)        */
/* ================================================================== */

static int file_age_sec(const char *path, unsigned long *ageSec)
{
    HANDLE h;
    FILETIME wt;
    ULARGE_INTEGER now, w;
    FILETIME nowFt;

    h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileTime(h, NULL, NULL, &wt)) { CloseHandle(h); return 0; }
    CloseHandle(h);
    GetSystemTimeAsFileTime(&nowFt);
    w.LowPart = wt.dwLowDateTime;
    w.HighPart = wt.dwHighDateTime;
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;
    if (now.QuadPart <= w.QuadPart) { *ageSec = 0; return 1; }
    *ageSec = (unsigned long)((now.QuadPart - w.QuadPart) / 10000000i64);
    return 1;
}

void ft_cleanup_parts(const char *dir, unsigned long ageSec)
{
    char pat[MAX_PATH];
    char inf[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    unsigned long age;

    if (!dir || !dir[0]) return;
    if (!join_path(pat, (int)sizeof pat, dir, "*.PAR")) return;
    h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        /* Only pairs with a sidecar are ours; stray user files stay. */
        if (!join_path(inf, (int)sizeof inf, dir, fd.cFileName)) continue;
        {
            int ln = (int)strlen(inf);
            if (ln > 4) {
                inf[ln - 4] = 0;
                strcat(inf, ".INF");
            }
        }
        if (!file_exists(inf)) continue;
        if (!file_age_sec(inf, &age)) continue;
        if (age < ageSec) continue;
        {
            char part[MAX_PATH];
            if (join_path(part, (int)sizeof part, dir, fd.cFileName)) {
                DeleteFileA(part);
                DeleteFileA(inf);
                ft_log("part expired", 0);
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* ================================================================== */
/* Network plumbing (Winsock 1.1, non-blocking)                       */
/* ================================================================== */

static int sock_open_connect(const char *ip, int port)
{
    struct sockaddr_in sa;
    unsigned long nb = 1;
    unsigned long a;

    if (!ip || !ip[0]) return 0;
    a = inet_addr(ip);
    if (a == INADDR_NONE) return 0;
    sSock = socket(AF_INET, SOCK_STREAM, 0);
    if (sSock == INVALID_SOCKET) return 0;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    sa.sin_addr.s_addr = a;
    ioctlsocket(sSock, FIONBIO, &nb);
    if (connect(sSock, (struct sockaddr *)&sa, (int)sizeof sa) == 0)
        return 1;                       /* connected immediately */
    if (WSAGetLastError() != WSAEWOULDBLOCK) {
        closesocket(sSock);
        sSock = INVALID_SOCKET;
        return 0;
    }
    return 1;                           /* connection in progress */
}

/* 1 = connected, 0 = still pending, -1 = failed. */
static int conn_check(void)
{
    fd_set wf;
    struct timeval tv;
    int rc, err = 0;
    int elen = (int)sizeof err;

    if (sSock == INVALID_SOCKET) return -1;
    FD_ZERO(&wf);
    FD_SET(sSock, &wf);
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    rc = select(0, NULL, &wf, NULL, &tv);
    if (rc == SOCKET_ERROR) return -1;
    if (rc == 0) return 0;
    if (getsockopt(sSock, SOL_SOCKET, SO_ERROR, (char *)&err, &elen) == SOCKET_ERROR)
        err = WSAGetLastError();
    return (err == 0) ? 1 : -1;
}

/* Flush sOut. 1 = fully sent, 0 = would block (retry later), -1 = error. */
static int out_flush(void)
{
    int n;
    while (sOutLen > 0) {
        n = send(sSock, sOut + sOutPos, sOutLen - sOutPos, 0);
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK) return 0;
            return -1;
        }
        if (n == 0) return 0;
        sOutPos += n;
        if (sOutPos >= sOutLen) {
            sOutLen = 0;
            sOutPos = 0;
            return 1;
        }
    }
    return 1;
}

/* Inbound pending buffer: reply line first, then leftover stream bytes. */
static int pend_feed(const char *buf, int n)
{
    if (sPendLen + n > (int)sizeof sPend) return -1;
    memcpy(sPend + sPendLen, buf, (size_t)n);
    sPendLen += n;
    return 0;
}

/* Extract the first CRLF-terminated line. 1 = line, 0 = incomplete,
 * -1 = line too long. Leftover bytes stay for the stream phase. */
static int pend_line(char *out, int cap)
{
    int i, n;

    for (i = 0; i < sPendLen; i++)
        if (sPend[i] == '\n') break;
    if (i >= sPendLen) return 0;
    n = i;
    if (n > 0 && sPend[n - 1] == '\r') n--;
    if (n >= cap) return -1;
    memcpy(out, sPend, (size_t)n);
    out[n] = 0;
    sPendLen -= i + 1;
    if (sPendLen < 0) sPendLen = 0;
    memmove(sPend, sPend + i + 1, (size_t)sPendLen);
    return 1;
}

/* Process at most FT_HASH_STEP_B bytes of the active verification job.
 * Returns 1 = done (compare sHashCtx against sHashExpected), 0 = pending,
 * -1 = input shrank (io error). Also feeds the GET running hash while
 * verifying so a resumed session needs no second pass. */
static int hash_job_step(DWORD now)
{
    unsigned long want, got;

    if (sHashLeft == 0) return 1;
    want = (sHashLeft > FT_HASH_STEP_B) ? FT_HASH_STEP_B : sHashLeft;
    got = (unsigned long)fread(sHashBuf, 1, want, sHashFile);
    if (got == 0) return -1;          /* source/part shorter than expected */
    amity_sha256_update(&sHashCtx, sHashBuf, got);
    sHashLeft -= got;
    if (sHashBuildRunning) {
        amity_sha256_update(&sSha, sHashBuf, got);
        sHashDone += got;
        if (sHashDone - sSafeLen >= FT_CHECKPOINT_B) {
            sSafeLen = sHashDone;
            sSafeCtx = sSha;
        }
    }
    sLastIo = now;
    return (sHashLeft == 0) ? 1 : 0;
}

/* Finalize the job's running hash into lowercase hex. */
static void hash_job_hex(char *out65)
{
    AmitySha256Ctx c = sHashCtx;
    unsigned char d[32];
    amity_sha256_final(&c, d);
    amity_sha256_hex(d, out65);
}

/* ================================================================== */
/* Stop / fail / cancel                                               */
/* ================================================================== */

static void checkpoint_hex(char *sha65)
{
    AmitySha256Ctx c = sSafeCtx;
    unsigned char d[32];
    amity_sha256_final(&c, d);
    amity_sha256_hex(d, sha65);
}

/* SHA-256 of an empty prefix (initial value for a fresh part sidecar). */
static void sha_empty_hex(char *sha65)
{
    AmitySha256Ctx c;
    unsigned char d[32];
    amity_sha256_init(&c);
    amity_sha256_final(&c, d);
    amity_sha256_hex(d, sha65);
}

/* Close everything; for a GET in the stream phase, keep the last verified
 * prefix (truncate the torn tail and refresh the .INF sidecar). */
static void stop_transfer(void)
{
    if (sHashFile) {
        fclose(sHashFile);
        sHashFile = NULL;
    }
    if (sFile) {
        if (sState == AMITY_FT_STATE_GET && sPhase == PH_STREAM) {
            char sha[AMITY_FT_HASH_MAX + 1];
            checkpoint_hex(sha);
            if (_chsize(_fileno(sFile), (long)sSafeLen) != 0)
                ft_log("part truncate failed", 0);
            inf_write(sInfPath, sMeta.token, sTotal, sSafeLen, sha);
            ft_log("part checkpoint", (int)sSafeLen);
        }
        fclose(sFile);
        sFile = NULL;
    }
    if (sSock != INVALID_SOCKET) {
        closesocket(sSock);
        sSock = INVALID_SOCKET;
    }
    /* Fresh empty part on a failed start is litter: remove it. */
    if (sFreshParts && sDone == 0) {
        DeleteFileA(sPartPath);
        DeleteFileA(sInfPath);
        sFreshParts = 0;
    }
    sPendLen = 0;
    sOutLen = 0;
    sChunkLen = 0;
}

static void fail(const char *text)
{
    if (sState != AMITY_FT_STATE_GET && sState != AMITY_FT_STATE_PUT) return;
    set_error(text);
    stop_transfer();
    set_status(sErrBuf);
    sState = AMITY_FT_STATE_ERROR;
    ft_log("transfer error", 0);
}

static void fail_host(const char *text)
{
    char buf[140];
    set_str(buf, (int)sizeof buf, E_HOSTREF);
    {
        int p = (int)strlen(buf);
        set_str(buf + p, (int)sizeof buf - p, text);
    }
    fail(buf);
}

/* ================================================================== */
/* GET: reply, stream, publish                                        */
/* ================================================================== */

static void handle_get_reply(const char *line)
{
    char buf[AMITY_FT_LINE_MAX + 1];
    char hs[AMITY_FT_HASH_MAX + 1];
    char *p, *a;
    unsigned long sz;

    set_str(buf, (int)sizeof buf, line);
    if (strncmp(buf, "FILE_ERROR|", 11) == 0) {
        fail_host(buf + 11);
        return;
    }
    if (strncmp(buf, "FILE_OK|", 8) != 0) {
        fail(E_REPLY);
        return;
    }
    p = buf + 8;
    a = strchr(p, '|');
    if (!a) {
        fail(E_REPLY);
        return;
    }
    *a = 0;
    sz = strtoul(p, NULL, 10);
    set_str(hs, (int)sizeof hs, a + 1);
    hex_lower(hs);
    if (sz != sTotal) {
        fail(E_SIZE);
        return;
    }
    if (strcmp(hs, sMeta.sha256) != 0) {
        fail(E_HASH);
        return;
    }
    sRemain = sTotal - sOffset;
    sDone = sOffset;
    sLastIo = GetTickCount();
    sPhase = PH_STREAM;
    set_status(T_RECV);
}

static void stream_bytes(const char *buf, int n, DWORD now)
{
    if (fwrite(buf, 1, (size_t)n, sFile) != (size_t)n) {
        fail(E_NET);
        return;
    }
    amity_sha256_update(&sSha, (const unsigned char *)buf, (unsigned long)n);
    sDone += (unsigned long)n;
    sRemain -= (unsigned long)n;
    sLastIo = now;
    if (sDone - sSafeLen >= FT_CHECKPOINT_B) {
        sSafeLen = sDone;
        sSafeCtx = sSha;
    }
}

/* Publish the completed .PAR: pick a free final name (FILE) or replace
 * the pending update slot (UPDATE). Returns 1 on success. */
/* Publish a completed UPDATE part to the fixed final slot (the pending
 * update file, not an active client slot - those are owned by the loader
 * agent). Windows 95 may omit or stub MoveFileExA, so it is resolved
 * dynamically; without it the previous staged file is preserved via a
 * safe 8.3 backup and restored if the replacement fails. The old slot is
 * never deleted in place. Returns 1 on success. */
static int publish_update(void)
{
    FARPROC p;
    char backup[MAX_PATH];
    char vname[16];
    char base[16];
    char ext[8];
    int n;

    p = GetProcAddress(GetModuleHandleA("kernel32"), "MoveFileExA");
    if (p) {
        typedef BOOL (__stdcall *MoveFileExFn)(LPCSTR, LPCSTR, DWORD);
        if (((MoveFileExFn)p)(sPartPath, sFinalPath, MOVEFILE_REPLACE_EXISTING))
            return 1;
    }

    if (!file_exists(sFinalPath))
        return (MoveFileA(sPartPath, sFinalPath) != 0);

    /* Preserve the previous staged file: move it aside first. */
    split83(sFull83, base, (int)sizeof base, ext, (int)sizeof ext);
    for (n = 0; n < 1000; n++) {
        variant_name(base, n, vname, (int)sizeof vname);
        strcat(vname, ".OLD");
        if (!join_path(backup, (int)sizeof backup, sMeta.destDir, vname))
            return 0;
        if (file_exists(backup)) continue;
        if (MoveFileA(sFinalPath, backup)) break;
        return 0;                     /* cannot move the slot aside */
    }
    if (n >= 1000) return 0;          /* no free backup name */
    if (!MoveFileA(sPartPath, sFinalPath)) {
        MoveFileA(backup, sFinalPath); /* restore the staged file */
        return 0;
    }
    DeleteFileA(backup);
    return 1;
}

static int publish_get(void)
{
    char base[16];
    char ext[8];
    char vname[16];
    char path[MAX_PATH];
    int n, ok = 0;

    if (sMeta.kind == AMITY_FT_KIND_UPDATE) {
        ok = publish_update();
    } else {
        split83(sFull83, base, (int)sizeof base, ext, (int)sizeof ext);
        for (n = 0; n < 1000 && !ok; n++) {
            if (n == 0) {
                set_str(vname, (int)sizeof vname, sFull83);
            } else {
                variant_name(base, n, vname, (int)sizeof vname);
                if (ext[0]) strcat(vname, ".");
                if (ext[0]) strcat(vname, ext);
            }
            if (!join_path(path, (int)sizeof path, sMeta.destDir, vname)) break;
            if (stricmp(path, sPartPath) == 0) continue;
            if (MoveFileA(sPartPath, path)) {
                set_str(sFinalPath, (int)sizeof sFinalPath, path);
                ok = 1;
            }
        }
    }
    if (!ok) return 0;
    DeleteFileA(sInfPath);
    return 1;
}

static void finish_get_stream(void)
{
    AmitySha256Ctx c = sSha;
    unsigned char d[32];
    char full[AMITY_FT_HASH_MAX + 1];

    fclose(sFile);
    sFile = NULL;
    amity_sha256_final(&c, d);
    amity_sha256_hex(d, full);
    if (strcmp(full, sMeta.sha256) != 0) {
        DeleteFileA(sPartPath);
        DeleteFileA(sInfPath);
        fail(E_HASH);
        return;
    }
    if (!publish_get()) {
        /* Keep the verified part + sidecar so the offer can retry or
         * publish offline once a name is free. */
        fail(E_NONAME);
        return;
    }
    sState = AMITY_FT_STATE_DONE;
    sDone = sTotal;
    set_status(T_DONE);
    ft_log("file published", 0);
}

/* ================================================================== */
/* PUT: reply, stream, final line                                     */
/* ================================================================== */

static void handle_put_reply(const char *line)
{
    char buf[AMITY_FT_LINE_MAX + 1];
    char *p;
    unsigned long off;

    set_str(buf, (int)sizeof buf, line);
    if (strncmp(buf, "FILE_ERROR|", 11) == 0) {
        fail_host(buf + 11);
        return;
    }
    if (strncmp(buf, "FILE_OK|", 8) != 0) {
        fail(E_REPLY);
        return;
    }
    p = buf + 8;
    off = strtoul(p, NULL, 10);
    if (off > sTotal) {
        fail(E_REPLY);
        return;
    }
    sOffset = off;
    sRemain = sTotal - off;
    sDone = off;
    sLastIo = GetTickCount();
    if (sRemain == 0) {
        sPhase = PH_FINAL;
        sPhaseTick = GetTickCount();
        set_status(T_REPLY);
        return;
    }
    sFile = fopen(sSrcPath, "rb");
    if (!sFile) {
        fail(E_NOFILE);
        return;
    }
    if (fseek(sFile, (long)off, SEEK_SET) != 0) {
        fclose(sFile);
        sFile = NULL;
        fail(E_CHANGED);
        return;
    }
    sPhase = PH_STREAM;
    set_status(T_SEND);
}

static void handle_put_final(const char *line)
{
    if (strncmp(line, "FILE_DONE|ok", 12) == 0) {
        sState = AMITY_FT_STATE_DONE;
        sDone = sTotal;
        set_status(T_DONE);
        ft_log("upload done", 0);
        return;
    }
    if (strncmp(line, "FILE_ERROR|", 11) == 0) {
        fail_host(line + 11);
        return;
    }
    fail(E_REPLY);
}

/* Pump incoming bytes until one CRLF line arrives, then call handler.
 * Leftover bytes stay in sPend for the stream phase. */
static void recv_line_phase(DWORD now, unsigned long timeoutMs,
                            void (*handler)(const char *))
{
    char buf[AMITY_FT_BUF];
    char line[AMITY_FT_LINE_MAX + 1];
    int i, n, rc;

    /* An earlier batch may already hold the whole line (e.g. FILE_DONE
     * that arrived in the same TCP segment as FILE_OK): drain sPend
     * before asking the socket for more. */
    rc = pend_line(line, (int)sizeof line);
    if (rc == 1) {
        handler(line);
        return;
    }
    if (rc < 0) {
        fail(E_LONGLINE);
        return;
    }
    for (i = 0; i < 8; i++) {
        n = recv(sSock, buf, (int)sizeof buf, 0);
        if (n > 0) {
            sLastIo = now;
            if (pend_feed(buf, n) < 0) {
                fail(E_LONGLINE);
                return;
            }
            rc = pend_line(line, (int)sizeof line);
            if (rc == 1) {
                handler(line);
                return;
            }
            if (rc < 0) {
                fail(E_LONGLINE);
                return;
            }
            continue;
        }
        if (n == 0) {
            fail(E_CLOSED);
            return;
        }
        {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK) break;
            fail(E_NET);
            return;
        }
    }
    if ((DWORD)(now - sPhaseTick) > timeoutMs)
        fail(E_TIMEOUT);
}

/* ================================================================== */
/* Tick: GET                                                          */
/* ================================================================== */

/* Forward declarations (defined in the "Start sessions" section). */
static int part_open_after(unsigned long off, int truncateFirst);
static int fresh_session(char *err, int errCap, int inSession);

/* ================================================================== */
/* Tick: GET                                                          */
/* ================================================================== */

static void tick_get(DWORD now)
{
    char buf[AMITY_FT_BUF];
    int n;

    switch (sPhase) {
    case PH_HASH: {
        /* Bounded verification of an owned part (resume / torn / complete). */
        char full[AMITY_FT_HASH_MAX + 1];
        int r = hash_job_step(now);

        if (r < 0) {
            fresh_session(NULL, 0, 1);   /* part vanished -> restart */
            return;
        }
        if (r == 0) break;
        hash_job_hex(full);
        if (strcmp(full, sHashExpected) != 0) {
            fresh_session(NULL, 0, 1);   /* corrupt prefix -> restart */
            return;
        }
        fclose(sHashFile);
        sHashFile = NULL;
        if (sHashMode == 1) {
            /* Complete and verified: publish without a network. */
            if (!publish_get()) {
                fail(E_NONAME);          /* verified part kept for retry */
                return;
            }
            sState = AMITY_FT_STATE_DONE;
            sDone = sTotal;
            set_status(T_DONE);
            ft_log("file published (offline)", 0);
            return;
        }
        /* Resume (2) or torn tail (3): keep the verified prefix. */
        sSafeLen = sOffset;
        sSafeCtx = sSha;
        if (!part_open_after(sOffset, (sHashMode == 3) ? 1 : 0)) {
            fail(E_DIR);
            return;
        }
        if (!sock_open_connect(sIp, sPort)) {
            fail(E_NET);               /* verified prefix kept for retry */
            return;
        }
        sPhase = PH_CONNECT;
        sPhaseTick = now;
        set_status(T_CONNECT);
        return;
    }

    case PH_CONNECT: {
        int rc = conn_check();
        if (rc == 1) {
            sOutLen = sprintf(sOut, "FILE_GET|%s|%lu\r\n", sMeta.token, sOffset);
            sOutPos = 0;
            sPhase = PH_SENDHEAD;
            sPhaseTick = now;
            set_status(T_QUERY);
        } else if (rc < 0) {
            fail(E_NET);
        } else if ((DWORD)(now - sPhaseTick) > FT_CONNECT_MS) {
            fail(E_TIMEOUT);
        }
        break;
    }
    case PH_SENDHEAD: {
        int rc = out_flush();
        if (rc == 1) {
            sPhase = PH_REPLY;
            sPhaseTick = now;
            sPendLen = 0;
            set_status(T_REPLY);
        } else if (rc < 0) {
            fail(E_NET);
        } else if ((DWORD)(now - sPhaseTick) > FT_REPLY_MS) {
            fail(E_TIMEOUT);
        }
        break;
    }
    case PH_REPLY:
        recv_line_phase(now, FT_REPLY_MS, handle_get_reply);
        break;

    case PH_STREAM: {
        unsigned long step = 0;
        if (sRemain == 0) {
            finish_get_stream();
            break;
        }
        while (sPendLen > 0 && step < FT_STREAM_STEP_B) {
            stream_bytes(sPend, sPendLen, now);
            if (sState != AMITY_FT_STATE_GET) return;
            step += (unsigned long)sPendLen;
            sPendLen = 0;
        }
        while (sRemain > 0 && step < FT_STREAM_STEP_B) {
            n = recv(sSock, buf, (int)sizeof buf, 0);
            if (n > 0) {
                stream_bytes(buf, n, now);
                if (sState != AMITY_FT_STATE_GET) return;
                step += (unsigned long)n;
                continue;
            }
            if (n == 0) {
                fail(E_CLOSED);
                return;
            }
            {
                int e = WSAGetLastError();
                if (e == WSAEWOULDBLOCK) break;
                fail(E_NET);
                return;
            }
        }
        if (sRemain == 0) {
            finish_get_stream();
            break;
        }
        if ((DWORD)(now - sLastIo) > FT_STREAM_IDLE_MS)
            fail(E_TIMEOUT);
        break;
    }

    default:
        break;
    }
}

/* ================================================================== */
/* Tick: PUT                                                          */
/* ================================================================== */

static void tick_put(DWORD now)
{
    int rc, n;

    switch (sPhase) {
    case PH_HASH: {
        /* Bounded verification of the source before the first byte goes out. */
        char full[AMITY_FT_HASH_MAX + 1];
        int r = hash_job_step(now);

        if (r < 0) {
            fail(E_CHANGED);           /* source shrank during the hash */
            return;
        }
        if (r == 0) break;
        hash_job_hex(full);
        if (strcmp(full, sHashExpected) != 0) {
            fail(E_CHANGED);           /* source differs from the offer */
            return;
        }
        fclose(sHashFile);
        sHashFile = NULL;
        if (!sock_open_connect(sIp, sPort)) {
            fail(E_NET);
            return;
        }
        sPhase = PH_CONNECT;
        sPhaseTick = now;
        set_status(T_CONNECT);
        break;
    }

    case PH_CONNECT: {
        int rc = conn_check();
        if (rc == 1) {
            sOutLen = sprintf(sOut, "FILE_PUT|%s\r\n", sMeta.token);
            sOutPos = 0;
            sPhase = PH_SENDHEAD;
            sPhaseTick = now;
            set_status(T_QUERY);
        } else if (rc < 0) {
            fail(E_NET);
        } else if ((DWORD)(now - sPhaseTick) > FT_CONNECT_MS) {
            fail(E_TIMEOUT);
        }
        break;
    }
    case PH_SENDHEAD: {
        rc = out_flush();
        if (rc == 1) {
            sPhase = PH_REPLY;
            sPhaseTick = now;
            sPendLen = 0;
            set_status(T_REPLY);
        } else if (rc < 0) {
            fail(E_NET);
        } else if ((DWORD)(now - sPhaseTick) > FT_REPLY_MS) {
            fail(E_TIMEOUT);
        }
        break;
    }
    case PH_REPLY:
        recv_line_phase(now, FT_REPLY_MS, handle_put_reply);
        break;

    case PH_STREAM: {
        unsigned long step = 0;
        while (sRemain > 0 && step < FT_STREAM_STEP_B) {
            if (sOutLen == 0) {
                n = (int)fread(sOut, 1, AMITY_FT_BUF, sFile);
                if (n == 0) {
                    fail(E_CHANGED);
                    return;
                }
                sChunkLen = n;
                sRemain -= (unsigned long)n;
                sOutLen = n;
                sOutPos = 0;
            }
            rc = out_flush();
            if (rc == 1) {
                sDone += (unsigned long)sChunkLen;
                step += (unsigned long)sChunkLen;
                sChunkLen = 0;
                sLastIo = now;
            } else if (rc == 0) {
                break;                 /* would block: keep pending chunk */
            } else {
                fail(E_NET);
                return;
            }
        }
        if (sRemain == 0 && sOutLen == 0 && sChunkLen == 0) {
            fclose(sFile);
            sFile = NULL;
            sPhase = PH_FINAL;
            sPhaseTick = now;
            set_status(T_REPLY);
            break;
        }
        if ((DWORD)(now - sLastIo) > FT_STREAM_IDLE_MS)
            fail(E_TIMEOUT);
        break;
    }

    case PH_FINAL:
        recv_line_phase(now, FT_REPLY_MS, handle_put_final);
        break;

    default:
        break;
    }
}

/* ================================================================== */
/* Start sessions                                                     */
/* ================================================================== */

static int resolve_start(const AmityFtMeta *m, const char *ip, int port,
                         char *err, int errCap)
{
    unsigned long a;

    if (!ip || !ip[0]) {
        if (err && errCap > 0) set_str(err, errCap, E_IP);
        return 0;
    }
    a = inet_addr(ip);
    if (a == INADDR_NONE) {
        if (err && errCap > 0) set_str(err, errCap, E_IP);
        return 0;
    }
    if (port < 1 || port > 65535) {
        if (err && errCap > 0) set_str(err, errCap, E_IP);
        return 0;
    }
    set_str(sIp, (int)sizeof sIp, ip);
    sPort = port;
    return 1;
}

/* Open the part file at the resumed offset. The verified prefix hash was
 * already built by the background job (or the part is fresh: off == 0),
 * so no synchronous re-hash happens here. truncateFirst removes a torn
 * tail before opening. Returns 1 on success. */
static int part_open_after(unsigned long off, int truncateFirst)
{
    if (off == 0) {
        sFile = fopen(sPartPath, "wb");
        if (!sFile) return 0;
        amity_sha256_init(&sSha);
    } else {
        if (truncateFirst) {
            FILE *t = fopen(sPartPath, "r+b");
            if (!t) return 0;
            if (_chsize(_fileno(t), (long)off) != 0) { fclose(t); return 0; }
            fclose(t);
        }
        sFile = fopen(sPartPath, "r+b");
        if (!sFile) return 0;
        if (fseek(sFile, (long)off, SEEK_SET) != 0) {
            fclose(sFile);
            sFile = NULL;
            return 0;
        }
    }
    sSafeLen = off;
    sSafeCtx = sSha;
    return 1;
}

/* GET: delete the old part pair and start a fresh download. With
 * inSession = 0 failures write *err (session not started yet); with
 * inSession = 1 failures go through fail() (session already running). */
static int fresh_session(char *err, int errCap, int inSession)
{
    char base[16];
    char ext[8];

    DeleteFileA(sPartPath);
    DeleteFileA(sInfPath);
    split83(sFull83, base, (int)sizeof base, ext, (int)sizeof ext);
    if (!locate_part(sMeta.destDir, base, sMeta.token, sPartPath,
                     (int)sizeof sPartPath, sInfPath, (int)sizeof sInfPath, 2)) {
        if (inSession) fail(E_NONAME);
        else if (err && errCap > 0) set_str(err, errCap, E_NONAME);
        return 0;
    }
    sFreshParts = 1;
    sOffset = 0;
    if (!ft_disk_ok(sMeta.destDir, sTotal - sOffset)) {
        if (inSession) fail(E_DISK);
        else if (err && errCap > 0) set_str(err, errCap, E_DISK);
        return 0;
    }
    if (!part_open_after(0, 0)) {
        if (inSession) fail(E_DIR);
        else if (err && errCap > 0) set_str(err, errCap, E_DIR);
        return 0;
    }
    {
        char sha[AMITY_FT_HASH_MAX + 1];
        sha_empty_hex(sha);
        inf_write(sInfPath, sMeta.token, sTotal, 0, sha);
    }
    if (!sock_open_connect(sIp, sPort)) {
        fclose(sFile);
        sFile = NULL;
        if (sFreshParts) {
            DeleteFileA(sPartPath);
            DeleteFileA(sInfPath);
            sFreshParts = 0;
        }
        if (inSession) fail(E_NET);
        else if (err && errCap > 0) set_str(err, errCap, E_NET);
        return 0;
    }
    sState = AMITY_FT_STATE_GET;
    sPhase = PH_CONNECT;
    sPhaseTick = sLastIo = GetTickCount();
    sDeadline = sPhaseTick + FT_TOTAL_MS;
    set_status(T_CONNECT);
    ft_log("get started", 0);
    return 1;
}

int ft_start_get(const AmityFtMeta *m, const char *ip, int port,
                 char *err, int errCap)
{
    char base[16];
    char ext[8];
    char prefixSha[AMITY_FT_HASH_MAX + 1];
    unsigned long off, plen;
    int rc;

    if (err && errCap > 0) err[0] = 0;
    if (sState == AMITY_FT_STATE_GET || sState == AMITY_FT_STATE_PUT) {
        if (err && errCap > 0) set_str(err, errCap, E_BUSY);
        return 0;
    }
    if (!ft_meta_valid(m, err, errCap)) return 0;
    if (!resolve_start(m, ip, port, err, errCap)) return 0;

    sMeta = *m;
    hex_lower(sMeta.sha256);
    hex_lower(sMeta.token);
    {
        char absDir[MAX_PATH];
        if (!dir_absolute(sMeta.destDir, absDir, (int)sizeof absDir)) {
            if (err && errCap > 0) set_str(err, errCap, E_DIR);
            return 0;
        }
        set_str(sMeta.destDir, (int)sizeof sMeta.destDir, absDir);
    }
    sTotal = sMeta.size;
    sFreshParts = 0;
    sPhase = PH_CONNECT;
    sSock = INVALID_SOCKET;
    sFile = NULL;
    sHashFile = NULL;
    sDone = 0;
    sOffset = 0;
    sRemain = 0;
    sChunkLen = 0;
    sPendLen = 0;
    sOutLen = 0;
    sFinalPath[0] = 0;

    /* Destination directory must exist (create on first use). */
    CreateDirectoryA(sMeta.destDir, NULL);
    {
        DWORD a = GetFileAttributesA(sMeta.destDir);
        if (a == 0xFFFFFFFF || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
            if (err && errCap > 0) set_str(err, errCap, E_DIR);
            return 0;
        }
    }

    /* Final 8.3 name: fixed update slot, or derived from the wire name. */
    if (sMeta.kind == AMITY_FT_KIND_UPDATE && sMeta.finalName[0]) {
        if (!ft_sanitize_name(sMeta.finalName, sFull83, (int)sizeof sFull83)) {
            if (err && errCap > 0) set_str(err, errCap, E_NAME);
            return 0;
        }
    } else {
        if (!ft_sanitize_name(sMeta.name, sFull83, (int)sizeof sFull83)) {
            if (err && errCap > 0) set_str(err, errCap, E_NAME);
            return 0;
        }
    }
    if (sMeta.kind == AMITY_FT_KIND_UPDATE) {
        if (!join_path(sFinalPath, (int)sizeof sFinalPath, sMeta.destDir, sFull83)) {
            if (err && errCap > 0) set_str(err, errCap, E_DIR);
            return 0;
        }
    }
    split83(sFull83, base, (int)sizeof base, ext, (int)sizeof ext);

    /* Cheap probe (no hashing): 0 = none, 2 = hopeless, 1 = verify needed. */
    rc = probe_cheap(sMeta.destDir, base, &sMeta, sPartPath, (int)sizeof sPartPath,
                     sInfPath, (int)sizeof sInfPath, &off, &plen,
                     prefixSha, (int)sizeof prefixSha);
    if (rc == 2) {
        DeleteFileA(sPartPath);
        DeleteFileA(sInfPath);
        rc = 0;
    }
    if (rc == 0) {
        /* Fresh download (no part): connect immediately, nothing to hash. */
        if (!fresh_session(err, errCap, 0)) return 0;
        return 1;
    }

    /* An owned part exists: verify it in bounded background steps so the
     * UI never blocks on a 16 MiB hash. */
    sOffset = off;
    if (!ft_disk_ok(sMeta.destDir, sTotal - off)) {
        if (err && errCap > 0) set_str(err, errCap, E_DISK);
        return 0;
    }
    if (off == plen && off == sTotal) {
        /* Complete: hash the whole part, then publish without a network. */
        if (off == 0) {
            /* Empty file: the empty-string hash decides immediately. */
            char empty[AMITY_FT_HASH_MAX + 1];
            sha_empty_hex(empty);
            if (strcmp(empty, sMeta.sha256) == 0) {
                if (!publish_get()) {
                    if (err && errCap > 0) set_str(err, errCap, E_NONAME);
                    return 0;      /* verified part kept for retry */
                }
                sState = AMITY_FT_STATE_DONE;
                sDone = sTotal;
                set_status(T_DONE);
                ft_log("file published (offline)", 0);
                return 1;
            }
            if (!fresh_session(err, errCap, 0)) return 0;
            return 1;
        }
        sHashMode = 1;
        sHashBuildRunning = 0;
        set_str(sHashExpected, (int)sizeof sHashExpected, sMeta.sha256);
        sHashLeft = off;
        sHashFile = fopen(sPartPath, "rb");
        if (!sHashFile) {
            DeleteFileA(sPartPath);
            DeleteFileA(sInfPath);
            if (!fresh_session(err, errCap, 0)) return 0;
            return 1;
        }
        amity_sha256_init(&sHashCtx);
        sHashDone = 0;
        sSafeLen = 0;
        sPhase = PH_HASH;
        sState = AMITY_FT_STATE_GET;
        sPhaseTick = sLastIo = GetTickCount();
        sDeadline = sPhaseTick + FT_TOTAL_MS;
        set_status(T_HASH);
        ft_log("verify complete part", (int)off);
        return 1;
    }

    /* Resume / torn tail: verify the prefix, build the running hash. */
    if (off == 0) {
        /* Nothing verified on disk: start over. */
        if (!fresh_session(err, errCap, 0)) return 0;
        return 1;
    }
    sHashMode = (plen > off) ? 3 : 2;
    sHashBuildRunning = 1;
    set_str(sHashExpected, (int)sizeof sHashExpected, prefixSha);
    sHashLeft = off;
    sHashFile = fopen(sPartPath, "rb");
    if (!sHashFile) {
        DeleteFileA(sPartPath);
        DeleteFileA(sInfPath);
        if (!fresh_session(err, errCap, 0)) return 0;
        return 1;
    }
    amity_sha256_init(&sHashCtx);
    amity_sha256_init(&sSha);      /* the job feeds the running hash too */
    sHashDone = 0;
    sSafeLen = 0;
    sPhase = PH_HASH;
    sState = AMITY_FT_STATE_GET;
    sPhaseTick = sLastIo = GetTickCount();
    sDeadline = sPhaseTick + FT_TOTAL_MS;
    set_status(T_HASH);
    ft_log("verify resume prefix", (int)off);
    return 1;
}

int ft_start_put(const AmityFtMeta *m, const char *srcPath, const char *ip,
                 int port, char *err, int errCap)
{
    if (err && errCap > 0) err[0] = 0;
    if (sState == AMITY_FT_STATE_GET || sState == AMITY_FT_STATE_PUT) {
        if (err && errCap > 0) set_str(err, errCap, E_BUSY);
        return 0;
    }
    if (!m || m->kind != AMITY_FT_KIND_FILE) {
        if (err && errCap > 0) set_str(err, errCap, E_NOUPD);
        return 0;
    }
    if (!ft_meta_valid(m, err, errCap)) return 0;
    if (!resolve_start(m, ip, port, err, errCap)) return 0;
    if (!srcPath || !srcPath[0]) {
        if (err && errCap > 0) set_str(err, errCap, E_NOFILE);
        return 0;
    }
    if (!GetFullPathNameA(srcPath, (DWORD)sizeof sSrcPath, sSrcPath, NULL)) {
        if (err && errCap > 0) set_str(err, errCap, E_NOFILE);
        return 0;
    }

    sMeta = *m;
    hex_lower(sMeta.sha256);
    hex_lower(sMeta.token);
    sTotal = sMeta.size;
    sFile = NULL;
    sDone = 0;
    sOffset = 0;
    sRemain = 0;
    sChunkLen = 0;
    sPendLen = 0;
    sOutLen = 0;
    sSock = INVALID_SOCKET;

    /* Open the source for the background verification hash. A changed or
     * missing source fails the session (E_CHANGED / E_NOFILE) instead of
     * freezing the UI with a synchronous 16 MiB hash. */
    sHashFile = fopen(sSrcPath, "rb");
    if (!sHashFile) {
        if (err && errCap > 0) set_str(err, errCap, E_NOFILE);
        return 0;
    }
    sHashMode = 0;                     /* PUT: source verify */
    sHashBuildRunning = 0;
    set_str(sHashExpected, (int)sizeof sHashExpected, sMeta.sha256);
    sHashLeft = sTotal;
    amity_sha256_init(&sHashCtx);
    sHashDone = 0;
    sSafeLen = 0;
    sPhase = PH_HASH;
    sState = AMITY_FT_STATE_PUT;
    sPhaseTick = sLastIo = GetTickCount();
    sDeadline = sPhaseTick + FT_TOTAL_MS;
    set_status(T_HASH);
    ft_log("put started", 0);
    return 1;
}

/* ================================================================== */
/* Public session API                                                 */
/* ================================================================== */

void ft_tick(void)
{
    DWORD now;

    if (sState != AMITY_FT_STATE_GET && sState != AMITY_FT_STATE_PUT) return;
    now = GetTickCount();
    /* Signed comparison keeps wrap safety for any session far below 2^31 ms. */
    if ((int)(now - sDeadline) > 0) {
        fail(E_TIMEOUT);
        return;
    }
    if (sState == AMITY_FT_STATE_GET) tick_get(now);
    else tick_put(now);
}

void ft_cancel(void)
{
    if (sState != AMITY_FT_STATE_GET && sState != AMITY_FT_STATE_PUT) return;
    stop_transfer();
    sState = AMITY_FT_STATE_IDLE;
    sStatusBuf[0] = 0;
    sErrBuf[0] = 0;
    ft_log("transfer cancelled", 0);
}

int ft_is_busy(void)
{
    return (sState == AMITY_FT_STATE_GET || sState == AMITY_FT_STATE_PUT) ? 1 : 0;
}

int ft_state(void)      { return sState; }
const char *ft_status_text(void) { return sStatusBuf; }
int ft_done_ok(void)    { return (sState == AMITY_FT_STATE_DONE) ? 1 : 0; }
const char *ft_result_path(void) { return sFinalPath; }
const char *ft_result_error(void) { return sErrBuf; }

unsigned long ft_bytes_done(void)  { return sDone; }
unsigned long ft_bytes_total(void) { return sTotal; }




