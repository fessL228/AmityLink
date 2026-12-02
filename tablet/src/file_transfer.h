#ifndef AMITY_FILE_TRANSFER_H
#define AMITY_FILE_TRANSFER_H

/* AmityLink tablet data-transfer core (Windows 95, Visual C++ 6.0,
 * Winsock 1.1, ANSI API only). Matches docs/file-transfer.md.
 *
 * Scope of this module:
 *   - GET (host -> tablet): ordinary import to INBOX and pending update
 *     files. Kind AMITY_FT_KIND_UPDATE publishes to a fixed final name
 *     (update slot) without any launcher/signing logic - that belongs to
 *     the loader agent and is NOT implemented here.
 *   - PUT (tablet -> host): ordinary files only (updates are receive-only).
 *   - Control-channel protocol (FILE_OFFER / FILE_SEND / FILE_RESULT,
 *     FILES|1 feature gate) is owned by the proto/main agents and is NOT
 *     part of this module. Callers parse it, validate the metadata and
 *     pass it here together with the target IPv4 address and TCP port.
 *
 * Protocol implemented here (data connection, first line CRLF, then raw
 * binary body, per docs/file-transfer.md):
 *   GET: "FILE_GET|<token>|<offset>" -> "FILE_OK|<size>|<sha256>" + body,
 *        or "FILE_ERROR|<text>".
 *   PUT: "FILE_PUT|<token>" -> "FILE_OK|<offset>", tablet sends body,
 *        host replies "FILE_DONE|ok" or "FILE_ERROR|<text>".
 *
 * Safety properties:
 *   - 16 MiB hard limit; validated token/size/hash; final length and
 *     SHA-256 verified before publish; mismatched hash is never published.
 *     Existing parts and upload sources are verified in bounded background
 *     steps (64 KiB per ft_tick) so a 16 MiB hash never freezes the UI.
 *   - Resume from a verified offset only: the temporary file stores a
 *     sidecar (.INF) with token, expected size, verified offset and the
 *     SHA-256 of the verified prefix; a torn tail is truncated, a corrupt
 *     prefix restarts the transfer.
 *   - Safe destination naming: 8.3 names without path; names cannot
 *     escape the destination directory; collisions get "~N" variants;
 *     existing user files are never deleted or overwritten (except a
 *     pending update slot, which is replaced on purpose).
 *   - Free-space check via GetDiskFreeSpaceA before a download starts.
 *   - Nothing is ever executed: no ShellExecute/CreateProcess here.
 *   - Fixed buffers only, no heap allocation, single session at a time.
 *
 * Requirements for the caller:
 *   - Winsock 1.1 must already be started (the app does this in net_start,
 *     WSAStartup 0x0101). This module never calls WSAStartup/WSACleanup.
 *   - ft_tick() must be called periodically from the window timer; every
 *     step is non-blocking and bounded, so UI/clock/stylus stay live.
 *   - Before the app calls net_shutdown(), cancel any active session with
 *     ft_cancel() so no socket is left open.
 */

#include <windows.h>

#define AMITY_FT_MAX_SIZE   (16u * 1024u * 1024u)   /* protocol limit, 16 MiB */
#define AMITY_FT_PORT_DEF   47891

#define AMITY_FT_TOKEN_MAX   32
#define AMITY_FT_HASH_MAX    64
#define AMITY_FT_NAME_MAX    63
#define AMITY_FT_LINE_MAX    512
#define AMITY_FT_BUF         8192

#define AMITY_FT_KIND_FILE    0
#define AMITY_FT_KIND_UPDATE  1

/* Validated transfer metadata supplied by the caller (proto/main agent). */
typedef struct AmityFtMeta {
    int           kind;                        /* AMITY_FT_KIND_FILE | _UPDATE */
    unsigned long size;                        /* expected bytes: FILE 0..16 MiB
                                                  (0 = empty file), UPDATE 1..16
                                                  MiB (updates cannot be empty) */
    char          sha256[AMITY_FT_HASH_MAX + 1];  /* 64 hex, lowercase */
    char          name[AMITY_FT_NAME_MAX + 1];    /* wire name, no path (FILE) */
    char          token[AMITY_FT_TOKEN_MAX + 1];  /* 32 hex, host-issued */
    char          destDir[MAX_PATH];              /* absolute destination dir */
    char          finalName[13];                  /* fixed 8.3 name (UPDATE);
                                                     empty = derive from name */
} AmityFtMeta;

/* Session states reported by ft_state(). */
#define AMITY_FT_STATE_IDLE    0
#define AMITY_FT_STATE_GET     1
#define AMITY_FT_STATE_PUT     2
#define AMITY_FT_STATE_DONE    3
#define AMITY_FT_STATE_ERROR   4

/* ---------- synchronous validation helpers ---------- */

/* Validate kind/size/hash/token/name/dir. 1 = ok; 0 = error text in err
 * (CP1251, truncated to errCap). */
int ft_meta_valid(const AmityFtMeta *m, char *err, int errCap);

/* 8.3-safe basename without a path: "BASE.EXT" (upper case, safe charset,
 * no separators, no device names). 1 = ok; 0 = invalid name. */
int ft_sanitize_name(const char *raw, char *out83, int cap);

/* Free disk space on the volume of dir >= needBytes (+64 KiB slack).
 * 1 = enough space; 0 = insufficient or volume unknown. */
int ft_disk_ok(const char *dir, unsigned long needBytes);

/* State of the temporary file "<base>.PAR" in dir for the given token
 * (base = sanitized name without extension). Used by the UI to show
 * "resume from 60%".
 *   0 = no usable part (start from 0);
 *   1 = resume possible, *offsetOut = verified offset;
 *   2 = part exists but is corrupt/unverified (delete and start from 0);
 *   3 = part is complete and its hash matches sha256Hex
 *       (publish without network), *offsetOut = size.
 * Synchronous: this hashes the part here (up to 16 MiB), so the UI
 * should call it sparingly. Session starts verify parts in bounded
 * background steps instead. */
int ft_part_state(const char *dir, const char *base, const char *token,
                  unsigned long size, const char *sha256Hex,
                  unsigned long *offsetOut);

/* ---------- session control (one session at a time) ---------- */

/* Start a download. Validation is synchronous; an already-complete or
 * partially verified part is checked in bounded background steps
 * (status "проверка") before connecting. On success the session runs
 * via ft_tick(). Returns 1 on success, 0 on error (text in err, CP1251). */
int ft_start_get(const AmityFtMeta *m, const char *ip, int port,
                 char *err, int errCap);

/* Start an upload of an existing local file (ordinary file only).
 * srcPath = full path of the file to send. The source is length- and
 * hash-verified against the metadata in bounded background steps
 * (status "проверка") before the first byte goes out; a missing file is
 * rejected synchronously, a changed source fails the session (E_CHANGED)
 * before anything is sent. */
int ft_start_put(const AmityFtMeta *m, const char *srcPath, const char *ip,
                 int port, char *err, int errCap);

/* Advance the current session; non-blocking, call from the window timer.
 * After DONE/ERROR the state persists until the next ft_start_*. */
void ft_tick(void);

/* Abort the current session: close the socket, keep the verified .PAR
 * prefix (and its .INF sidecar) so the same offer can resume later. */
void ft_cancel(void);

int  ft_is_busy(void);
int  ft_state(void);
const char *ft_status_text(void);     /* short CP1251 status */
int  ft_done_ok(void);                /* 1 = last session finished OK */
const char *ft_result_path(void);     /* published path after success */
const char *ft_result_error(void);    /* CP1251 error text after failure */
unsigned long ft_bytes_done(void);    /* progress */
unsigned long ft_bytes_total(void);

/* Expiry: delete ".PAR"/".INF" pairs in dir whose last write is older than
 * ageSec. Pairs are transfer artifacts (the .INF marks them as ours);
 * stray user files without a sidecar are left alone. */
void ft_cleanup_parts(const char *dir, unsigned long ageSec);

#endif /* AMITY_FILE_TRANSFER_H */
