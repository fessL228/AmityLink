#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "store.h"
#include "notes.h"

#define INI_NAME "amity.ini"

/* ---------- путь ---------- */

int amity_app_dir(char *out, int cap)
{
    char path[MAX_PATH];
    int i, n;

    if (!out || cap <= 0) return 0;
    n = (int)GetModuleFileNameA(NULL, path, (DWORD)sizeof path);
    if (n <= 0 || n >= (int)sizeof path) return 0;
    for (i = n - 1; i >= 0; i--)
        if (path[i] == '\\' || path[i] == '/') break;
    if (i < 0) return 0;
    i++;
    if (i >= cap) i = cap - 1;
    memcpy(out, path, (size_t)i);
    out[i] = 0;
    return 1;
}

static int ini_path(char *out, int cap)
{
    char dir[MAX_PATH];
    if (!amity_app_dir(dir, (int)sizeof dir)) return 0;
    if ((int)strlen(dir) + (int)strlen(INI_NAME) + 1 > cap) return 0;
    strcpy(out, dir);
    strcat(out, INI_NAME);
    return 1;
}

/* Обрезает пробелы и табуляции по краям. */
static void trim(char *s)
{
    int n, i;

    n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i > 0) {
        n = (int)strlen(s + i);
        memmove(s, s + i, (size_t)n + 1);
    }
}

/* ---------- [net] ---------- */

void store_net_defaults(AmityNetConfig *n)
{
    if (!n) return;
    n->host[0] = 0;
    n->port = AMITY_STORE_PORT_DEF;
    strcpy(n->broadcast, "255.255.255.255");
    n->discoverPort = 47890;
}

int store_load_net(AmityNetConfig *n)
{
    char path[MAX_PATH];
    FILE *f;

    if (!n) return 0;
    store_net_defaults(n);
    if (!ini_path(path, (int)sizeof path)) return 0;

    f = fopen(path, "r");
    if (!f) return 0;
    fclose(f);

    GetPrivateProfileStringA("net", "Host", "", n->host, (DWORD)sizeof n->host, path);
    trim(n->host);
    GetPrivateProfileStringA("net", "Broadcast", "255.255.255.255",
                             n->broadcast, (DWORD)sizeof n->broadcast, path);
    trim(n->broadcast);
    if (!n->broadcast[0]) strcpy(n->broadcast, "255.255.255.255");

    n->port = (int)GetPrivateProfileIntA("net", "Port", AMITY_STORE_PORT_DEF, path);
    if (n->port < 1 || n->port > 65535) n->port = AMITY_STORE_PORT_DEF;

    n->discoverPort = (int)GetPrivateProfileIntA("net", "DiscoverPort", 47890, path);
    if (n->discoverPort < 1 || n->discoverPort > 65535) n->discoverPort = 47890;
    return 1;
}

void store_save_net(const AmityNetConfig *n)
{
    char path[MAX_PATH];
    char buf[32];

    if (!n) return;
    if (!ini_path(path, (int)sizeof path)) return;

    WritePrivateProfileStringA("net", "Host", n->host, path);
    sprintf(buf, "%d", n->port);
    WritePrivateProfileStringA("net", "Port", buf, path);
    WritePrivateProfileStringA("net", "Broadcast", n->broadcast, path);
    sprintf(buf, "%d", n->discoverPort);
    WritePrivateProfileStringA("net", "DiscoverPort", buf, path);
}

/* ---------- [alarm] ---------- */

static int parse_hhmm_ini(const char *s, int *hh, int *mi)
{
    int h, m;

    if (!s || !s[0]) return 0;
    if (strlen(s) == 5 && s[2] == ':') {
        h = (s[0] - '0') * 10 + (s[1] - '0');
        m = (s[3] - '0') * 10 + (s[4] - '0');
    } else if (strlen(s) == 4) {
        h = (s[0] - '0') * 10 + (s[1] - '0');
        m = (s[2] - '0') * 10 + (s[3] - '0');
    } else {
        return 0;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) return 0;
    *hh = h;
    *mi = m;
    return 1;
}

int store_load_alarm(AmityState *s, long *lastRingDay)
{
    char path[MAX_PATH];
    char buf[64];
    int hh, mi;

    if (!s) return 0;
    if (lastRingDay) *lastRingDay = 0;
    s->alarmEnabled = 0;
    s->alarmHour = 0;
    s->alarmMin = 0;
    s->alarmDateY = 0;
    s->alarmDateM = 0;
    s->alarmDateD = 0;
    if (!ini_path(path, (int)sizeof path)) return 0;

    buf[0] = 0;
    GetPrivateProfileStringA("alarm", "HHMM", "", buf, (DWORD)sizeof buf, path);
    trim(buf);
    if (parse_hhmm_ini(buf, &hh, &mi)) {
        s->alarmHour = hh;
        s->alarmMin = mi;
        s->alarmEnabled = (int)GetPrivateProfileIntA("alarm", "Enabled", 1, path) ? 1 : 0;
    }
    s->alarmDateY = (int)GetPrivateProfileIntA("alarm", "StartYear", 0, path);
    s->alarmDateM = (int)GetPrivateProfileIntA("alarm", "StartMonth", 0, path);
    s->alarmDateD = (int)GetPrivateProfileIntA("alarm", "StartDay", 0, path);
    /* escrow (хост v105): правка сохранена, но ALARM_SET_ACK|ok ещё не
       пришёл.  Переживает перезапуск, чтобы входящий snapshot не затирал
       правку раньше времени; снимается ACK или переподключением. */
    s->alarmDirty = GetPrivateProfileIntA("alarm", "Pending", 0, path) ? 1 : 0;
    if (lastRingDay)
        *lastRingDay = (long)GetPrivateProfileIntA("alarm", "LastRingDay", 0, path);
    return 1;
}

void store_save_alarm(const AmityState *s, long lastRingDay)
{
    char path[MAX_PATH];
    char buf[64];

    if (!s) return;
    if (!ini_path(path, (int)sizeof path)) return;

    if (s->alarmEnabled)
        sprintf(buf, "%02d:%02d", s->alarmHour, s->alarmMin);
    else
        buf[0] = 0;
    WritePrivateProfileStringA("alarm", "HHMM", buf, path);

    sprintf(buf, "%d", s->alarmEnabled ? 1 : 0);
    WritePrivateProfileStringA("alarm", "Enabled", buf, path);
    sprintf(buf, "%d", s->alarmDateY);
    WritePrivateProfileStringA("alarm", "StartYear", buf, path);
    sprintf(buf, "%d", s->alarmDateM);
    WritePrivateProfileStringA("alarm", "StartMonth", buf, path);
    sprintf(buf, "%d", s->alarmDateD);
    WritePrivateProfileStringA("alarm", "StartDay", buf, path);
    sprintf(buf, "%ld", lastRingDay);
    WritePrivateProfileStringA("alarm", "LastRingDay", buf, path);
    sprintf(buf, "%d", s->alarmDirty ? 1 : 0);
    WritePrivateProfileStringA("alarm", "Pending", buf, path);
}

/* ---------- [ui] ---------- */

int store_load_page(void)
{
    char path[MAX_PATH];
    int page;

    if (!ini_path(path, (int)sizeof path)) return AMITY_PAGE_HOME;
    page = (int)GetPrivateProfileIntA("ui", "Page", AMITY_PAGE_HOME, path);
    if (page < 0 || page > AMITY_PAGE_NOTES) page = AMITY_PAGE_HOME;
    return page;
}

void store_save_page(int page)
{
    char path[MAX_PATH];
    char buf[16];

    if (page < 0 || page > AMITY_PAGE_NOTES) page = AMITY_PAGE_HOME;
    if (!ini_path(path, (int)sizeof path)) return;
    sprintf(buf, "%d", page);
    WritePrivateProfileStringA("ui", "Page", buf, path);
}

/* ---------- [ui] язык и тема ---------- */

void store_ui_defaults(int *lang, int *theme)
{
    if (lang) *lang = 0;      /* русский */
    if (theme) *theme = 0;    /* светлая */
}

int store_load_ui(int *lang, int *theme)
{
    char path[MAX_PATH];
    int l, t;

    if (!ini_path(path, (int)sizeof path)) {
        store_ui_defaults(lang, theme);
        return 0;
    }
    l = (int)GetPrivateProfileIntA("ui", "Lang", 0, path);
    t = (int)GetPrivateProfileIntA("ui", "Theme", 0, path);
    if (l != 0 && l != 1) l = 0;
    if (t != 0 && t != 1) t = 0;
    if (lang) *lang = l;
    if (theme) *theme = t;
    return 1;
}

void store_save_ui(int lang, int theme)
{
    char path[MAX_PATH];
    char buf[8];

    if (!ini_path(path, (int)sizeof path)) return;
    sprintf(buf, "%d", lang ? 1 : 0);
    WritePrivateProfileStringA("ui", "Lang", buf, path);
    sprintf(buf, "%d", theme ? 1 : 0);
    WritePrivateProfileStringA("ui", "Theme", buf, path);
}

/* ---------- [заметки] ---------- */

static int notes_path(char *out, int cap)
{
    char dir[MAX_PATH];
    if (!amity_app_dir(dir, (int)sizeof dir)) return 0;
    if ((int)strlen(dir) + 9 + 1 > cap) return 0;
    strcpy(out, dir);
    strcat(out, "notes.dat");
    return 1;
}

int store_notes_load(unsigned char *bits, int bytes)
{
    char path[MAX_PATH];
    FILE *f;
    int n;

    if (!bits || bytes < AMITY_NOTE_BYTES) return 0;
    memset(bits, 0, (size_t)bytes);
    if (!notes_path(path, (int)sizeof path)) return 0;

    f = fopen(path, "rb");
    if (!f) return 0;
    n = (int)fread(bits, 1, (size_t)AMITY_NOTE_BYTES, f);
    fclose(f);
    return (n == AMITY_NOTE_BYTES) ? 1 : 0;
}

void store_notes_save(const unsigned char *bits, int bytes)
{
    char path[MAX_PATH];
    char tmp[MAX_PATH];
    FILE *f;

    if (!bits || bytes < AMITY_NOTE_BYTES) return;
    if (!notes_path(path, (int)sizeof path)) return;
    if ((int)strlen(path) + 5 >= (int)sizeof tmp) return;
    strcpy(tmp, path);
    strcat(tmp, ".tmp");

    f = fopen(tmp, "wb");
    if (!f) return;
    if (fwrite(bits, 1, (size_t)AMITY_NOTE_BYTES, f) != (size_t)AMITY_NOTE_BYTES) {
        fclose(f);
        DeleteFileA(tmp);
        return;
    }
    fclose(f);

    /* Атомарная замена: MoveFileExA есть в Windows 95. */
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(path);
        MoveFileA(tmp, path);
    }
}
