/*
 * AmityLink launcher -- test stub client.
 *
 * Behaviour selected at compile time:
 *   /DSTUB_MODE_READY   signals AMITY_READY_EVENT, stays alive briefly
 *   /DSTUB_MODE_CRASH   exits immediately without signaling
 *   /DSTUB_MODE_HANG    never signals, stays alive (timeout path)
 * Default (no define): same as READY.
 *
 * The stub appends one line to stub.log in the current directory so tests can
 * see which slot ran. It is a test fixture only, not part of the release.
 */
#include <windows.h>
#include <stdio.h>

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nShow)
{
    char name[256];
    char self[MAX_PATH];
    DWORD n;
    HANDLE ev = NULL;
    FILE *f;

    (void)hInst; (void)hPrev; (void)lpCmdLine; (void)nShow;

    n = GetEnvironmentVariableA("AMITY_READY_EVENT", name, sizeof(name));
    GetModuleFileNameA(NULL, self, sizeof(self));

    f = fopen("stub.log", "a");
    if (f) {
        fprintf(f, "ran: %s ready_event=%s\n",
                self, (n > 0 && n < sizeof(name)) ? name : "(none)");
        fclose(f);
    }

#if defined(STUB_MODE_CRASH)
    return 0; /* exit immediately, no signal */
#elif defined(STUB_MODE_HANG)
    for (;;) Sleep(10000); /* never signal */
#else
    if (n > 0 && n < sizeof(name))
        ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
    if (ev) {
        SetEvent(ev);
        CloseHandle(ev);
    }
    Sleep(2000);
    return 0;
#endif
}
