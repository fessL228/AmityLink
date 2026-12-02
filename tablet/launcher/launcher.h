/*
 * AmityLink tablet launcher -- shared declarations.
 * Target: Windows 95 / AMD Am5x86, ANSI C (Visual C++ 6.0), ASCII sources.
 * This is the standalone launcher under tablet/launcher/; it does not share
 * code with the main tablet client (tablet/src).
 */
#ifndef AMITY_LAUNCHER_H
#define AMITY_LAUNCHER_H

#include <windows.h>
#include <stddef.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>

#ifndef INVALID_FILE_ATTRIBUTES /* not exposed by the VC6 headers under WIN32_LEAN_AND_MEAN */
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFF)
#endif

/* --- file names (8.3, same directory as AMITY.INI) --- */
#define L_SLOT_A 'A'
#define L_SLOT_B 'B'
#define L_SLOT_OTHER(c) ((c) == L_SLOT_A ? L_SLOT_B : L_SLOT_A)

#define L_FILE_SLOT_A       "CLIENTA.EXE"
#define L_FILE_SLOT_B       "CLIENTB.EXE"
#define L_FILE_NEW_A        "CLIENTA.NEW"
#define L_FILE_NEW_B        "CLIENTB.NEW"
#define L_FILE_BACKUP_A     "CLIENTA.OLD"
#define L_FILE_BACKUP_B     "CLIENTB.OLD"
#define L_FILE_STATE        "AMITY.STA"
#define L_FILE_STATE_TMP    "AMITY.ST1"
#define L_FILE_REQ_INSTALL  "INSTALL.REQ"
#define L_FILE_REQ_ROLLBACK "ROLLBACK.REQ"
#define L_FILE_PACKAGE      "UPDATE.PKG"
#define L_FILE_LOG          "AMITY.LDR"
#define L_FILE_PID          "AMITY.PID"

/* readiness event handshake (client side API) */
#define L_READY_EVENT_ENV   "AMITY_READY_EVENT"
#define L_READY_TIMEOUT_ENV "AMITY_READY_TIMEOUT_MS"
#define L_READY_TIMEOUT_DEFAULT_MS 30000

/* bounded typed handoff: before starting a client the loader waits for the
   previous client process to exit. The PID is recorded in AMITY.PID by the
   loader run that spawned that client; it is only waited on after verifying
   (Toolhelp snapshot) that the PID really is a CLIENTA/CLIENTB.EXE process.
   The previous process is never terminated. 0 disables the wait. */
#define L_HANDOFF_TIMEOUT_ENV "AMITY_HANDOFF_TIMEOUT_MS"
#define L_HANDOFF_TIMEOUT_DEFAULT_MS 5000

/* --- .AMU package layout (see docs/file-transfer.md, tools/update_package.py) --- */
#define L_AMU_MAGIC            "AMITYUP\0"
#define L_AMU_HEADER_SIZE      56
#define L_AMU_SIG_SIZE         64
#define L_AMU_PREFIX           (L_AMU_HEADER_SIZE + L_AMU_SIG_SIZE) /* 120 */
#define L_MAX_PACKAGE_BYTES    (16 * 1024 * 1024)
#define L_MAX_EXE_BYTES        (L_MAX_PACKAGE_BYTES - L_AMU_PREFIX)
#define L_AMU_FORMAT_VERSION   1
#define L_AMU_PLATFORM_WIN95_X86 1

/* --- small helpers (static per translation unit) --- */

static void l_snprintf(char *buf, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (n > 0) {
        _vsnprintf(buf, n - 1, fmt, ap);
        buf[n - 1] = '\0';
    }
    va_end(ap);
}

static unsigned long load_u16le(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8);
}

static unsigned long load_u32le(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8)
         | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static void make_path(char *out, size_t n, const char *dir, const char *name)
{
    size_t d = strlen(dir);
    if (n == 0) return;
    if (d > 0 && dir[d - 1] == '\\') {
        l_snprintf(out, n, "%s%s", dir, name);
    } else {
        l_snprintf(out, n, "%s\\%s", dir, name);
    }
}

static const char *slot_file(char slot)
{
    return slot == L_SLOT_A ? L_FILE_SLOT_A : L_FILE_SLOT_B;
}

static const char *slot_new_file(char slot)
{
    return slot == L_SLOT_A ? L_FILE_NEW_A : L_FILE_NEW_B;
}

static const char *slot_backup_file(char slot)
{
    return slot == L_SLOT_A ? L_FILE_BACKUP_A : L_FILE_BACKUP_B;
}

static int path_exists(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void remove_path(const char *path)
{
    DeleteFileA(path);
}

static long file_size_path(const char *path)
{
    FILE *f = fopen(path, "rb");
    long sz;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    sz = ftell(f);
    fclose(f);
    return sz;
}

/* --- shared services (implemented in main.c) --- */
void log_line(const char *dir, const char *fmt, ...);
int pe_check_win95_file(const char *path);

#endif /* AMITY_LAUNCHER_H */
