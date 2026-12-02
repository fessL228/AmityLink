/*
 * AmityLink tablet launcher -- main entry and orchestration.
 *
 * Target: Windows 95 / AMD Am5x86, ANSI C (Visual C++ 6.0), ASCII sources,
 * Winsock not used, no SSE. Runs from the same directory as AMITY.INI.
 *
 * Responsibilities (see README.md for the full flow):
 *   1. Single instance, own directory, AMITY.LDR log, AMITY.STA state.
 *   2. ROLLBACK.REQ  -> switch active slot to the last good slot.
 *   3. INSTALL.REQ   -> validate UPDATE.PKG (.AMU), copy the verified EXE into
 *      the inactive slot, trial-run it, promote only after the readiness
 *      acknowledgment; fall back (or defer) on any failure.
 *   4. Normal start  -> run the active slot; if it does not acknowledge
 *      readiness, fall back to the last good slot.
 *
 * LASTGOOD is the distinct previously validated slot (the rollback and reboot
 * fallback target). It is rewritten only at promotion (-> previous active),
 * on fallback (-> the slot that failed this boot but was validated earlier)
 * or at the PE-switch. Routine startups never collapse it onto the active
 * slot, so explicit rollback stays possible after an update + reboots.
 *
 * Before any client start the loader performs a bounded, typed handoff wait:
 * AMITY.PID (written by the launcher run that spawned the client) must belong
 * to a CLIENTA.EXE / CLIENTB.EXE process (checked via a Toolhelp snapshot,
 * not by PID alone), and the loader waits up to AMITY_HANDOFF_TIMEOUT_MS
 * (default 5 s) for that process to exit. The previous client is never
 * terminated. If it does not exit in time the loader defers and exits,
 * leaving INSTALL.REQ/ROLLBACK.REQ and UPDATE.PKG in place for the next start.
 */
#include <windows.h>
#include <tlhelp32.h>
#include <stdlib.h>
#include <errno.h>
#include "launcher.h"
#include "state.h"
#include "amu.h"
#include "amity_update_public_key.h"

static int get_own_dir(char *dir, size_t n)
{
    DWORD got = GetModuleFileNameA(NULL, dir, (DWORD)n);
    char *slash;
    if (got == 0 || got >= n) return 0;
    slash = strrchr(dir, '\\');
    if (slash) *slash = '\0';
    return 1;
}

void log_line(const char *dir, const char *fmt, ...)
{
    char path[MAX_PATH];
    char msg[512];
    char ts[24];
    SYSTEMTIME st;
    FILE *f;
    va_list ap;

    make_path(path, sizeof(path), dir, L_FILE_LOG);
    GetLocalTime(&st);
    l_snprintf(ts, sizeof(ts), "%02u-%02u %02u:%02u:%02u",
               (unsigned)st.wMonth, (unsigned)st.wDay,
               (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);

    va_start(ap, fmt);
    _vsnprintf(msg, sizeof(msg) - 1, fmt, ap);
    msg[sizeof(msg) - 1] = '\0';
    va_end(ap);

    if (file_size_path(path) > 65536) remove_path(path); /* keep the log small */
    f = fopen(path, "ab");
    if (!f) return;
    fprintf(f, "[%s] %s\r\n", ts, msg);
    fclose(f);
}

static void fatal_box(const char *dir, const char *text)
{
    log_line(dir, "FATAL: %s", text);
    MessageBoxA(NULL, text, "AmityLink", MB_OK | MB_ICONERROR);
}

int pe_check_win95_file(const char *path)
{
    unsigned char img[4096];
    FILE *f;
    size_t got;
    unsigned long e_lfanew, optional, opt_size, machine, pe_magic;
    unsigned long sub_major, sub_minor, subsystem;

    f = fopen(path, "rb");
    if (!f) return 0;
    got = fread(img, 1, sizeof(img), f);
    fclose(f);
    if (got < 64) return 0;
    if (!(img[0] == 'M' && img[1] == 'Z')) return 0;

    e_lfanew = load_u32le(img + 0x3C);
    optional = e_lfanew + 24;
    if (e_lfanew < 64) return 0;
    if ((size_t)optional + 70 > got) return 0;
    if (!(img[e_lfanew] == 'P' && img[e_lfanew + 1] == 'E'
          && img[e_lfanew + 2] == 0 && img[e_lfanew + 3] == 0)) return 0;

    machine = load_u16le(img + e_lfanew + 4);
    opt_size = load_u16le(img + e_lfanew + 20);
    pe_magic = load_u16le(img + optional);
    if (machine != 0x014C || pe_magic != 0x010B || opt_size < 70) return 0;
    if ((unsigned long)optional + opt_size > (unsigned long)got) return 0;

    sub_major = load_u16le(img + optional + 48);
    sub_minor = load_u16le(img + optional + 50);
    subsystem = load_u16le(img + optional + 68);
    if (sub_major > 4 || (sub_major == 4 && sub_minor > 0)) return 0;
    if (subsystem != 2 && subsystem != 3) return 0;
    return 1;
}

static int pe_check_slot(const char *dir, char slot)
{
    char path[MAX_PATH];
    make_path(path, sizeof(path), dir, slot_file(slot));
    return pe_check_win95_file(path);
}

static long slot_version(const LauncherState *st, char slot)
{
    return slot == L_SLOT_A ? st->ver_a : st->ver_b;
}

static DWORD ready_timeout(void)
{
    char buf[32];
    DWORD n = GetEnvironmentVariableA(L_READY_TIMEOUT_ENV, buf, sizeof(buf));
    long v;
    if (n > 0 && n < sizeof(buf)) {
        v = strtol(buf, NULL, 10);
        if (v >= 1000 && v <= 120000) return (DWORD)v;
    }
    return L_READY_TIMEOUT_DEFAULT_MS;
}

static DWORD handoff_timeout(void)
{
    char buf[32];
    DWORD n = GetEnvironmentVariableA(L_HANDOFF_TIMEOUT_ENV, buf, sizeof(buf));
    long v;
    if (n > 0 && n < sizeof(buf)) {
        v = strtol(buf, NULL, 10);
        if (v >= 0 && v <= 30000) return (DWORD)v;
    }
    return L_HANDOFF_TIMEOUT_DEFAULT_MS;
}

/* Record the PID of the client this run has just spawned (overwritten on
   every spawn). Consumed by the next loader run's handoff wait. */
static void write_pid_file(const char *dir, DWORD pid)
{
    char path[MAX_PATH];
    FILE *f;
    make_path(path, sizeof(path), dir, L_FILE_PID);
    f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "%lu\r\n", (unsigned long)pid);
    fclose(f);
}

/* Returns 1 when pid currently belongs to one of our client slots. The PID
   alone is not trusted: on a fresh boot a PID from the previous session can
   easily be reused by an unrelated process, and the loader must not wait on
   (or be blocked by) that process. */
static int pid_is_client(DWORD pid)
{
    HANDLE snap;
    PROCESSENTRY32 pe;
    int found = 0;
    int is_client = 0;

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 1; /* cannot verify: assume ours */
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                found = 1;
                is_client = (_stricmp(pe.szExeFile, L_FILE_SLOT_A) == 0
                          || _stricmp(pe.szExeFile, L_FILE_SLOT_B) == 0);
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    if (!found) return 1; /* not in the snapshot: resolve via the wait below */
    return is_client;
}

/*
 * Bounded typed handoff. Returns 1 when no previous client needs waiting on
 * (no record, malformed record, not a client process, or it has exited);
 * returns 0 when the recorded previous client is still alive after the
 * timeout -- the caller must defer and exit without starting anything.
 * Never terminates the previous process.
 */
static int wait_previous_client(const char *dir, DWORD timeout_ms)
{
    char path[MAX_PATH];
    char buf[32];
    FILE *f;
    DWORD pid;
    HANDLE h;
    DWORD r;

    make_path(path, sizeof(path), dir, L_FILE_PID);
    f = fopen(path, "rb");
    if (!f) return 1;
    {
        size_t got = fread(buf, 1, sizeof(buf) - 1, f);
        buf[got] = '\0';
    }
    fclose(f);

    /* Strict decimal parse into the full DWORD range. write_pid_file() stores
       the PID as %lu, and Windows PIDs are unsigned DWORDs that can exceed
       LONG_MAX (QEMU reported 4294890177), so strtol() would overflow and
       truncate the value. Accept only digits, 1..4294967295, no sign. */
    {
        char *p = buf;
        char *endp;
        unsigned long v;

        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p < '0' || *p > '9') {
            log_line(dir, "%s malformed; ignoring", L_FILE_PID);
            remove_path(path);
            return 1;
        }
        errno = 0;
        v = strtoul(p, &endp, 10);
        if (errno == ERANGE || endp == p || v == 0 || v > 0xFFFFFFFFUL) {
            log_line(dir, "%s malformed; ignoring", L_FILE_PID);
            remove_path(path);
            return 1;
        }
        while (*endp == ' ' || *endp == '\t' || *endp == '\r' || *endp == '\n') endp++;
        if (*endp != '\0') {
            log_line(dir, "%s malformed; ignoring", L_FILE_PID);
            remove_path(path);
            return 1;
        }
        pid = (DWORD)v;
    }

    if (!pid_is_client(pid)) {
        log_line(dir, "%s pid %lu is not a client slot process; ignoring",
                 L_FILE_PID, (unsigned long)pid);
        remove_path(path);
        return 1;
    }

    h = OpenProcess(PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!h) {
        log_line(dir, "previous client pid %lu already exited", (unsigned long)pid);
        remove_path(path);
        return 1;
    }

    r = WaitForSingleObject(h, timeout_ms);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) {
        log_line(dir, "previous client pid %lu exited; handoff complete",
                 (unsigned long)pid);
        remove_path(path);
        CloseHandle(h);
        return 1;
    }

    log_line(dir, "previous client pid %lu still running after %lu ms; "
                  "deferring to the next launcher start",
             (unsigned long)pid, (unsigned long)timeout_ms);
    CloseHandle(h);
    return 0;
}

/*
 * Start the client in `slot` and wait for the readiness acknowledgment.
 * The client receives the event name via the AMITY_READY_EVENT environment
 * variable, opens the event and signals it once its window, timer and local
 * state are up (offline, no network needed).
 * Returns 1 when acknowledged; 0 on create/PE failure, early exit or timeout.
 */
static int run_slot(const char *dir, char slot, DWORD timeout_ms)
{
    char path[MAX_PATH];
    char name[96];
    char cmd[2 * MAX_PATH + 8];
    HANDLE ev;
    HANDLE handles[2];
    PROCESS_INFORMATION pi;
    STARTUPINFOA si;
    DWORD r;
    int ok = 0;

    make_path(path, sizeof(path), dir, slot_file(slot));
    if (!pe_check_win95_file(path)) {
        log_line(dir, "slot %c: %s is not a valid Win95 PE; not running",
                 slot, path);
        return 0;
    }

    l_snprintf(name, sizeof(name), "AMITY_READY_%lu_%lu",
               (unsigned long)GetCurrentProcessId(),
               (unsigned long)GetTickCount());
    ev = CreateEventA(NULL, TRUE, FALSE, name);
    if (!ev) {
        log_line(dir, "slot %c: CreateEvent failed (%lu)", slot, GetLastError());
        return 0;
    }
    if (!SetEnvironmentVariableA(L_READY_EVENT_ENV, name)) {
        log_line(dir, "slot %c: SetEnvironmentVariable failed (%lu)",
                 slot, GetLastError());
        CloseHandle(ev);
        return 0;
    }

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    l_snprintf(cmd, sizeof(cmd), "\"%s\"", path);
    if (!CreateProcessA(path, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        log_line(dir, "slot %c: CreateProcess failed (%lu)", slot, GetLastError());
        SetEnvironmentVariableA(L_READY_EVENT_ENV, NULL);
        CloseHandle(ev);
        return 0;
    }
    CloseHandle(pi.hThread);
    write_pid_file(dir, pi.dwProcessId);

    log_line(dir, "slot %c: started pid %lu; waiting for readiness (%lu ms)",
             slot, (unsigned long)pi.dwProcessId, (unsigned long)timeout_ms);

    handles[0] = ev;
    handles[1] = pi.hProcess;
    r = WaitForMultipleObjects(2, handles, FALSE, timeout_ms);

    if (r == WAIT_OBJECT_0) {
        log_line(dir, "slot %c: readiness acknowledged", slot);
        ok = 1;
    } else if (r == WAIT_OBJECT_0 + 1) {
        log_line(dir, "slot %c: process exited before acknowledging", slot);
    } else {
        log_line(dir, "slot %c: readiness timeout; terminating process", slot);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }

    CloseHandle(pi.hProcess);
    CloseHandle(ev);
    SetEnvironmentVariableA(L_READY_EVENT_ENV, NULL);
    return ok;
}

/*
 * Handle INSTALL.REQ. Returns 1 when the update was installed and promoted
 * (the new client is already running, loader should exit 0); 0 otherwise.
 * UPDATE.PKG is only accepted after this explicit local request.
 */
static int handle_install(const char *dir, LauncherState *st, DWORD timeout)
{
    char pkg[MAX_PATH], req[MAX_PATH], tmp[MAX_PATH];
    char slotpath[MAX_PATH], backup[MAX_PATH];
    AmuInfo info;
    char inactive;
    long active_ver;
    int acked;

    make_path(pkg, sizeof(pkg), dir, L_FILE_PACKAGE);
    make_path(req, sizeof(req), dir, L_FILE_REQ_INSTALL);

    if (!path_exists(pkg)) {
        log_line(dir, "INSTALL.REQ present but UPDATE.PKG missing; request rejected");
        remove_path(req);
        return 0;
    }
    if (!amu_parse(dir, &info)) {
        log_line(dir, "UPDATE.PKG failed validation (format, size, signature or SHA-256); request rejected");
        remove_path(req);
        return 0;
    }

    active_ver = slot_version(st, st->active);
    if (active_ver > 0 && info.version <= active_ver) {
        log_line(dir, "UPDATE.PKG version %ld is not newer than active %ld; request rejected",
                 info.version, active_ver);
        remove_path(req);
        return 0;
    }

    inactive = L_SLOT_OTHER(st->active);
    make_path(slotpath, sizeof(slotpath), dir, slot_file(inactive));
    make_path(backup, sizeof(backup), dir, slot_backup_file(inactive));

    /* Interrupted-write recovery: a backup left by a previous install run
       (power loss after the commit move, before promote/restore) is put back
       into the inactive slot first, so the extraction below starts from the
       pre-update executable again. */
    if (path_exists(backup)) {
        log_line(dir, "install backup %s present; restoring inactive slot %c",
                 backup, inactive);
        remove_path(slotpath);
        if (!MoveFileA(backup, slotpath)) {
            log_line(dir, "install backup restore failed (%lu); slot %c left empty",
                     GetLastError(), inactive);
            remove_path(backup);
        }
    }

    log_line(dir, "installing update v%ld into inactive slot %c (active %c)",
             info.version, inactive, st->active);

    if (!amu_extract(dir, &info, inactive, tmp, sizeof(tmp))) {
        log_line(dir, "update payload copy/verification failed; request rejected");
        remove_path(req);
        return 0;
    }

    /* commit: move the previous inactive executable aside (the active slot
       file is never touched), then put the candidate in its place. The backup
       is kept until the candidate promotes, so a failed trial can restore the
       previously validated executable -- important when the inactive slot is
       the distinct LASTGOOD slot of a second update. */
    if (path_exists(slotpath)) {
        if (!MoveFileA(slotpath, backup)) {
            log_line(dir, "backup move failed (%lu); install aborted", GetLastError());
            remove_path(tmp);
            remove_path(req);
            return 0;
        }
    }
    if (!MoveFileA(tmp, slotpath)) {
        log_line(dir, "commit move failed (%lu); restoring inactive slot from backup",
                 GetLastError());
        remove_path(tmp);
        if (path_exists(backup)) {
            if (MoveFileA(backup, slotpath))
                log_line(dir, "inactive slot %c restored from backup", inactive);
        }
        remove_path(req);
        return 0;
    }

    /* trial run: promote only after the candidate acknowledges readiness */
    log_line(dir, "trial run of candidate in slot %c", inactive);
    acked = run_slot(dir, inactive, timeout);
    if (acked) {
        char prev = st->active;
        st->active = inactive;
        st->lastgood = prev; /* preserve the previously working slot */
        if (inactive == L_SLOT_A) st->ver_a = info.version;
        else st->ver_b = info.version;
        state_save(dir, st);
        remove_path(req);
        remove_path(pkg);
        remove_path(backup); /* the old inactive executable is superseded */
        log_line(dir, "candidate acknowledged; promoted: active %c, last good %c",
                 st->active, st->lastgood);
        return 1;
    }

    log_line(dir, "candidate did not acknowledge readiness; restoring previous "
                  "inactive slot %c", inactive);
    if (path_exists(backup)) {
        remove_path(slotpath);
        if (MoveFileA(backup, slotpath))
            log_line(dir, "inactive slot %c restored from backup", inactive);
        else
            log_line(dir, "restore failed (%lu); inactive slot %c left empty",
                     GetLastError(), inactive);
    }
    remove_path(req); /* consume the request; UPDATE.PKG is kept for a retry */
    return 0;
}

/* Restore AMITY.STA if only the temp copy survived an interrupted write. */
static void state_recover_stale(const char *dir)
{
    char sta[MAX_PATH], st1[MAX_PATH];
    make_path(sta, sizeof(sta), dir, L_FILE_STATE);
    make_path(st1, sizeof(st1), dir, L_FILE_STATE_TMP);
    if (path_exists(sta) && path_exists(st1)) {
        log_line(dir, "%s leftover; removing", L_FILE_STATE_TMP);
        remove_path(st1);
    } else if (!path_exists(sta) && path_exists(st1)) {
        log_line(dir, "%s missing but %s present; restoring",
                 L_FILE_STATE, L_FILE_STATE_TMP);
        if (MoveFileA(st1, sta)) log_line(dir, "state restored");
        else log_line(dir, "state restore failed (%lu)", GetLastError());
    }
}

static int key_is_placeholder(void)
{
    int i;
    for (i = 0; i < 32; i++) if (amity_update_public_key[i] != 0) return 0;
    return 1;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nShow)
{
    char dir[MAX_PATH];
    char path[MAX_PATH];
    HANDLE mutex;
    LauncherState st;
    DWORD timeout;
    DWORD hto;
    int acked;

    (void)hInst; (void)hPrev; (void)lpCmdLine; (void)nShow;

    /* single instance: the client may relaunch the loader; a live loader wins */
    mutex = CreateMutexA(NULL, TRUE, "AmityLinkLauncher");
    if (mutex == NULL) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    if (!get_own_dir(dir, sizeof(dir))) {
        MessageBoxA(NULL, "AmityLink: cannot locate the AMITY.EXE directory.",
                    "AmityLink", MB_OK | MB_ICONERROR);
        CloseHandle(mutex);
        return 1;
    }
    SetCurrentDirectoryA(dir);
    log_line(dir, "AmityLink launcher start");

    if (key_is_placeholder())
        log_line(dir, "public key is the all-zero placeholder; updates will be "
                      "rejected until a real key is compiled in");

    state_recover_stale(dir);
    if (!state_load(dir, &st)) {
        log_line(dir, "state file corrupt; resetting to defaults");
        state_defaults(&st);
        state_save(dir, &st);
    }

    /* distribution safety check: the active slot must be a genuine Win95 PE */
    if (!pe_check_slot(dir, st.active)) {
        char other = L_SLOT_OTHER(st.active);
        if (pe_check_slot(dir, other)) {
            log_line(dir, "active slot %c failed the Win95/PE check; switching to %c",
                     st.active, other);
            st.active = other;
            st.lastgood = other;
            state_save(dir, &st);
        } else {
            fatal_box(dir, "No usable client found (CLIENTA.EXE / CLIENTB.EXE "
                           "missing or not a Win95 PE).");
            CloseHandle(mutex);
            return 1;
        }
    }

    timeout = ready_timeout();

    /* bounded typed handoff: if the previous client (spawned by the last
       loader run) is still shutting down, wait for it before doing anything
       that starts a client; if it does not exit in time, defer this run.
       The previous process is never terminated. */
    hto = handoff_timeout();
    if (hto > 0 && !wait_previous_client(dir, hto)) {
        log_line(dir, "handoff wait failed; deferring request handling to the "
                      "next launcher start");
        CloseHandle(mutex);
        return 0;
    }

    /* 1. rollback request (written by the GUI, then the client closed) */
    make_path(path, sizeof(path), dir, L_FILE_REQ_ROLLBACK);
    if (path_exists(path)) {
        char fb = st.lastgood;
        log_line(dir, "ROLLBACK.REQ present");
        if (fb != st.active && pe_check_slot(dir, fb)) {
            log_line(dir, "rolling back: active %c -> last good %c", st.active, fb);
            st.active = fb;
            state_save(dir, &st);
        } else {
            log_line(dir, "rollback skipped (last good %c equals active or unusable)", fb);
        }
        remove_path(path);
    }

    /* 2. install request: accepted only with a valid signed package */
    make_path(path, sizeof(path), dir, L_FILE_REQ_INSTALL);
    if (path_exists(path)) {
        if (handle_install(dir, &st, timeout)) {
            log_line(dir, "launcher exiting (candidate already running)");
            CloseHandle(mutex);
            return 0;
        }
    }

    /* 3. normal start with fallback to the last good slot */
    acked = run_slot(dir, st.active, timeout);
    if (acked) {
        /* routine startup: keep the distinct last-good slot as the rollback
           and reboot-fallback target. It is only rewritten at promotion,
           fallback or the PE-switch, never collapsed onto the active slot. */
        if (st.lastgood != st.active)
            log_line(dir, "client running in slot %c; last good slot %c preserved",
                     st.active, st.lastgood);
        else
            log_line(dir, "client running in slot %c; no distinct last good slot",
                     st.active);
        CloseHandle(mutex);
        return 0;
    }
    log_line(dir, "active slot %c did not confirm readiness", st.active);
    {
        char fb = st.lastgood;
        if (fb != st.active) {
            if (pe_check_slot(dir, fb)) {
                log_line(dir, "falling back to last good slot %c", fb);
                acked = run_slot(dir, fb, timeout);
                if (acked) {
                    char prev = st.active; /* failed this boot, validated earlier */
                    st.active = fb;
                    st.lastgood = prev; /* keep it as the distinct rollback target */
                    state_save(dir, &st);
                    log_line(dir, "fallback client running in slot %c; last good "
                                  "slot %c preserved", fb, st.lastgood);
                    CloseHandle(mutex);
                    return 0;
                }
                log_line(dir, "fallback slot %c also failed readiness", fb);
                fatal_box(dir, "Both client slots failed to start.");
                CloseHandle(mutex);
                return 1;
            }
            log_line(dir, "last good slot %c file invalid", fb);
            fatal_box(dir, "The last good client file is missing or not a Win95 PE.");
            CloseHandle(mutex);
            return 1;
        }
        log_line(dir, "no separate fallback slot (last good equals active)");
        fatal_box(dir, "The client did not confirm startup.");
        CloseHandle(mutex);
        return 1;
    }
}
