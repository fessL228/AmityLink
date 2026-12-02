#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "proto.h"

/* Предел размера передаваемого файла (docs/file-transfer.md, 16 МиБ).
   Ядро file_transfer.h объявляет то же число, но модуль разбора не должен
   зависеть от модуля передачи. */
#define AMITY_FT_SIZE_MAX (16u * 1024u * 1024u)

/* ---------- состояние модуля ---------- */

static int sFlags;                  /* накопленные флаги побочных эффектов */
static long sPingTick;              /* tick из последнего входящего PING */

static long  sPingSentSeq;          /* номер нашего PING, ждущего PONG */
static DWORD sPingSentTick;         /* когда он ушёл; 0 — ответа не ждём */

static __int64 sClockBase;          /* локальные секунды в точке синхронизации */
static DWORD   sClockTick;          /* GetTickCount в этой точке */
static int     sClockValid;
static int     sClockLocked;        /* часы исправлены один раз за запуск:
                                       дальше TIME/PONG/ALARM ход не трогают */

/* Каскад новостей: NEWS_BEGIN … NEWS_ITEM … NEWS_END.  Пока BEGIN не закрыт
   NEWS_END, основной список s->news не трогается — на экране остаётся
   прошлый набор даже при обрыве посреди передачи. */
static AmityNewsItem sNewsStage[AMITY_MAX_NEWS];
static int  sNewsStageCount;
static int  sNewsStaging;

/* v105: id строк ленты (NEWS_REF) в каскаде новостей; каскад прогноза по
   часам (WX_DETAIL_BEGIN/WX_SLOT/WX_DETAIL_END); каскад текста новости
   (NEWS_TEXT_BEGIN/LINE/END).  Все три вводятся в состояние атомарно на
   закрывающем END, чтобы обрыв посреди каскада не портил экран. */
static char  sNewsIdStage[AMITY_MAX_NEWS][33];
static AmityWxSlot sWxStage[AMITY_MAX_WX_SLOTS];
static int   sWxStageCount;
static int   sWxStageTotal;
static int   sWxStaging;
static int   sNewsTextStaging;
static int   sNewsTextStageCount;
static char  sNewsTextStageId[33];
static int   sNewsTextStagePage;
static int   sNewsTextStagePages;
static int   sNewsTextStageKind;
static char  sNewsTextStageLines[AMITY_MAX_NEWS_TEXT][80];

/* ---------- короткие строки ---------- */

static void set_str(char *dst, int cap, const char *src)
{
    int n;
    if (cap <= 0) return;
    n = (int)strlen(src);
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

/* ---------- гражданская дата ----------
   Тот же алгоритм, что и в render.cpp: дни от 1970-01-01 без таблиц. */

long amity_days_from_civil(int y, int m, int d)
{
    long yy = (long)(y - (m <= 2 ? 1 : 0));
    long era = (yy >= 0 ? yy : yy - 399) / 400;
    long yoe = yy - era * 400;
    long mm = (long)m + (m > 2 ? -3 : 9);
    long doy = (153 * mm + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void amity_civil_from_days(long z, int *y, int *m, int *d)
{
    long era, doe, yoe, y2, doy, mp;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y2 = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(y2 + (*m <= 2 ? 1 : 0));
}

void amity_split_seconds(__int64 secs, int *y, int *m, int *d,
                         int *hh, int *mi, int *ss)
{
    __int64 v = secs;
    long days, rem;
    if (v < 0) v = 0;
    days = (long)(v / 86400);
    rem = (long)(v % 86400);
    *hh = (int)(rem / 3600);
    *mi = (int)((rem / 60) % 60);
    *ss = (int)(rem % 60);
    amity_civil_from_days(days, y, m, d);
}

__int64 amity_make_seconds(int y, int m, int d, int hh, int mi, int ss)
{
    long days = amity_days_from_civil(y, m, d);
    return (__int64)days * 86400 + (__int64)hh * 3600 + (__int64)mi * 60 + ss;
}

/* ---------- часы ---------- */

void proto_clock_set(__int64 epochUtc, int utcOffsetMin)
{
    sClockBase = epochUtc + (__int64)utcOffsetMin * 60;
    sClockTick = GetTickCount();
    sClockValid = 1;
}

__int64 proto_clock_now(void)
{
    DWORD elapsed;
    if (!sClockValid) return (__int64)0;
    /* DWORD-разность переживает переполнение GetTickCount через 49 суток */
    elapsed = (DWORD)(GetTickCount() - sClockTick);
    return sClockBase + (__int64)(elapsed / 1000);
}

int proto_clock_synced(void)
{
    return sClockValid;
}

/* ---------- служебное ---------- */

int proto_take_flags(void)
{
    int f = sFlags;
    sFlags = 0;
    return f;
}

long proto_take_ping_tick(void)
{
    long t = sPingTick;
    sPingTick = 0;
    return t;
}

void proto_note_ping_send(long seq)
{
    sPingSentSeq = seq;
    sPingSentTick = GetTickCount();
    if (!sPingSentTick) sPingSentTick = 1;    /* 0 зарезервирован под «не ждём» */
}

void proto_reset_ping(void)
{
    sPingSentSeq = 0;
    sPingSentTick = 0;
}

long proto_sync_age_sec(void)
{
    DWORD elapsed;
    if (!sClockValid) return -1;              /* синхронизации не было */
    /* DWORD-разность переживает переполнение GetTickCount через 49 суток */
    elapsed = (DWORD)(GetTickCount() - sClockTick);
    return (long)(elapsed / 1000);
}

void proto_reset(AmityState *s)
{
    sFlags = 0;
    sPingTick = 0;
    sPingSentSeq = 0;
    sPingSentTick = 0;
    sClockBase = 0;
    sClockTick = GetTickCount();
    sClockValid = 0;
    sClockLocked = 0;                /* первый корректный TIME за запуск снова ставит часы */
    sNewsStageCount = 0;
    sNewsStaging = 0;
    memset(sNewsIdStage, 0, sizeof sNewsIdStage);
    sWxStageCount = 0;
    sWxStageTotal = 0;
    sWxStaging = 0;
    sNewsTextStaging = 0;
    sNewsTextStageCount = 0;
    sNewsTextStageId[0] = 0;
    if (!s) return;
    s->macroResult = -1;
    s->macroResultId = 0;
    s->latencyMs = -1;                        /* нет данных до первого PONG */
    s->featureOn = 0;                         /* расширения заново согласуем */
    s->noteResult = -1;
    s->noteResultId = 0;
    s->filesOn = 0;                           /* FILES|1 заново согласуем */
    s->detailsOn = 0;                         /* DETAILS|1 заново согласуем */
    s->wxDetailValid = 0;
    s->wxDetailLoading = 0;
    s->wxDetailReqTick = 0;
    s->newsReaderPage = 0;
    s->newsReaderPages = 0;
    s->newsReaderKind = 0;
    s->newsReaderLoading = 0;
    s->newsReaderReqTick = 0;
    s->newsReaderCount = 0;
    s->newsReaderId[0] = 0;
    s->newsReaderRow = -1;
    s->newsReaderTitle[0] = 0;
    s->alarmEditActive = 0;
    s->alarmEditHour = 0;
    s->alarmEditMin = 0;
    s->alarmEditEnabled = 0;
    s->alarmSentHour = 0;
    s->alarmSentMin = 0;
    s->alarmSentEnabled = 0;
    s->alarmInFlight = 0;
    s->alarmResend = 0;
    s->offerKind = 0;
    s->offerToken[0] = 0;
    s->offerName[0] = 0;
    s->offerSize = 0;
    s->offerSha[0] = 0;
    s->putPending = 0;
    s->putId = 0;
    s->putPath[0] = 0;
    s->putName[0] = 0;
    s->putSize = 0;
    s->putSha[0] = 0;
    s->putToken[0] = 0;
    s->putRejectToken[0] = 0;
    s->putResult = -1;
    s->putDone = 0;
    s->putResultText[0] = 0;
    s->ftState = AMITY_FT_UI_IDLE;
    s->ftBusy = 0;
    s->ftDone = 0;
    s->ftTotal = 0;
    s->ftStatus[0] = 0;
    s->ftError[0] = 0;
    s->ftResultPath[0] = 0;
    s->updVersion = 0;
    s->updReady = 0;
}

/* ---------- разбор полей ----------
   Поля отделены '|'. Числовые поля читаются по одному, текстовое поле
   события берётся как остаток строки, поэтому символ '|' внутри текста не
   ломает разбор. */

typedef struct {
    const char *p;
    int done;
} Cursor;

/* Возвращает 1, если поле взято; 0 — строка кончилась; -1 — поле слишком длинное. */
static int next_field(Cursor *c, char *dst, int cap)
{
    const char *start;
    int len, n;

    if (c->done) return 0;
    start = c->p;
    while (*c->p && *c->p != '|') c->p++;
    len = (int)(c->p - start);
    if (len > AMITY_MAX_FIELD) return -1;
    n = (len < cap - 1) ? len : cap - 1;
    memcpy(dst, start, (size_t)n);
    dst[n] = 0;
    if (*c->p == '|') c->p++;
    else c->done = 1;
    return 1;
}

/* Остаток строки одним полем. */
static int rest_field(Cursor *c, char *dst, int cap)
{
    const char *start;
    int len, n;

    if (c->done) return 0;
    start = c->p;
    len = (int)strlen(start);
    if (len > AMITY_MAX_FIELD) return -1;
    n = (len < cap - 1) ? len : cap - 1;
    memcpy(dst, start, (size_t)n);
    dst[n] = 0;
    c->p += len;
    c->done = 1;
    return 1;
}

/* Строгое десятичное число: только цифры, необязательный минус, не более
   9 цифр и проверка переполнения (epochSeconds — 10 цифр, но в 32-битный
   long влезает до 2 147 483 647, то есть до 2038 года). */
static int parse_num(const char *s, long *out)
{
    long v = 0;
    int digits = 0, neg = 0;

    if (!s || !s[0]) return 0;
    if (*s == '-') { neg = 1; s++; }
    if (!*s) return 0;
    while (*s) {
        if (*s < '0' || *s > '9') return 0;
        if (digits >= 10) return 0;
        if (v > 214748363L) return 0;
        v = v * 10 + (*s - '0');
        s++;
        digits++;
    }
    *out = neg ? -v : v;
    return 1;
}

static int is_digits(const char *s, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9') return 0;
    return 1;
}

/* Строго n шестнадцатеричных символов (0-9a-fA-F).  Токены и SHA-256 в
   протоколе — hex; регистр не важен, ядро передачи приводит к нижнему. */
static int is_hex(const char *s, int n)
{
    int i;
    char c;
    if (!s) return 0;
    if ((int)strlen(s) != n) return 0;
    for (i = 0; i < n; i++) {
        c = s[i];
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f') &&
            !(c >= 'A' && c <= 'F')) return 0;
    }
    return 1;
}

/* Строгое десятичное 0..2147483647 (до 10 цифр) — для generation в PLAYBACK.
   parse_num() не годится: он допускает не более 9 цифр. */
static int parse_u31(const char *s, long *out)
{
    long v = 0;
    int digits = 0;

    if (!s || !s[0]) return 0;
    while (*s) {
        if (*s < '0' || *s > '9') return 0;
        if (digits >= 10) return 0;
        /* 10-я цифра допустима, только если 9 первых цифр не превышают
           214748364: при равенстве десятая цифра не больше 7.  Иначе
           v * 10 переполнило бы 32-битный long. */
        if (digits == 9 &&
            (v > 214748364L || (v == 214748364L && (*s - '0') > 7)))
            return 0;
        v = v * 10 + (*s - '0');
        s++;
        digits++;
    }
    if (v > 2147483647L) return 0;
    *out = v;
    return 1;
}

/* Ограничение длины текстового поля по контракту команды.  Возвращает 1,
   если поле влезает, 0 — если длиннее; само поле уже скопировано в dst. */
static int fits(int len, int max)
{
    return len <= max;
}

/* "0730" или "07:30" -> 7, 30.
   Возвращает 1 при разборе, 0 для пустого поля (будильник выключен), -1 при ошибке. */
static int parse_hhmm(const char *s, int *hh, int *mi)
{
    int h, m;

    if (!s[0]) return 0;
    if (strlen(s) == 4 && is_digits(s, 4)) {
        h = (s[0] - '0') * 10 + (s[1] - '0');
        m = (s[2] - '0') * 10 + (s[3] - '0');
    } else if (strlen(s) == 5 && s[2] == ':' && is_digits(s, 2) && is_digits(s + 3, 2)) {
        h = (s[0] - '0') * 10 + (s[1] - '0');
        m = (s[3] - '0') * 10 + (s[4] - '0');
    } else {
        return -1;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    *hh = h;
    *mi = m;
    return 1;
}

static int icon_from_name(const char *name)
{
    if (strcmp(name, "browser") == 0) return 1;
    if (strcmp(name, "music") == 0) return 2;
    if (strcmp(name, "term") == 0) return 3;
    if (strcmp(name, "light") == 0) return 4;
    if (strcmp(name, "lock") == 0) return 5;
    if (strcmp(name, "note") == 0) return 6;
    return 0;                            /* play и всё незнакомое */
}

/* ---------- обработчики команд ---------- */

#define NEED_FIELD(cur_, buf_) \
    do { \
        int _r = next_field((cur_), (buf_), (int)sizeof(buf_)); \
        if (_r < 0) return AMITY_LINE_FIELD_LONG; \
        if (_r == 0) return AMITY_LINE_BAD; \
    } while (0)

/* TIME|<epoch>|<offset>|<alarmHHMM>|<enabled> */
static int cmd_time(AmityState *s, Cursor *c)
{
    char a[16], b[16], hhmm[16], en[16];
    long epoch, off, enabled;
    int hh = 0, mi = 0, alarmOn = 0, r;

    NEED_FIELD(c, a);
    NEED_FIELD(c, b);
    NEED_FIELD(c, hhmm);
    NEED_FIELD(c, en);
    if (!parse_num(a, &epoch)) return AMITY_LINE_BAD;
    if (!parse_num(b, &off)) return AMITY_LINE_BAD;
    if (!parse_num(en, &enabled)) return AMITY_LINE_BAD;
    if (off < -1440 || off > 1440) return AMITY_LINE_BAD;
    if (epoch < 0) return AMITY_LINE_BAD;

    r = parse_hhmm(hhmm, &hh, &mi);
    if (r < 0) return AMITY_LINE_BAD;
    if (r == 1) alarmOn = (enabled != 0) ? 1 : 0;

    /* будильник применяется всегда, даже когда часы уже исправлены; но не
       поверх незавершённой правки редактора (alarmEditActive) и не раньше
       ALARM_SET_ACK|ok или переподключения (alarmDirty): свежий snapshot
       не должен затирать правку пользователя (хост v105).  Часы при этом
       ставятся как обычно. */
    if (!s->alarmEditActive && !s->alarmDirty) {
        if (s->alarmEnabled != alarmOn || s->alarmHour != hh || s->alarmMin != mi)
            sFlags |= AMITY_PF_SAVE_ALARM;
        s->alarmEnabled = alarmOn;
        s->alarmHour = hh;
        s->alarmMin = mi;
    }

    if (!sClockLocked) {
        /* первый корректный TIME за запуск ставит часы и фиксирует смещение;
           дальше циферблат идёт по монотонному GetTickCount и повторные
           TIME/переподключения его не переставляют (docs/protocol.md) */
        s->utcOffsetMin = (int)off;
        proto_clock_set((__int64)epoch, (int)off);
        s->localSeconds = proto_clock_now();
        s->syncTime = 1;
        sClockLocked = 1;
    }

    sFlags |= AMITY_PF_TIME;
    return AMITY_LINE_OK;
}

/* ALARM|<epoch>|<offset>|<alarmHHMM>|<startYear>|<startMonth>|<startDay> */
static int cmd_alarm(AmityState *s, Cursor *c)
{
    char a[16], b[16], hhmm[16], sy[16], sm[16], sd[16];
    long epoch, off, y, m, d;
    int hh = 0, mi = 0, alarmOn = 0, r;

    NEED_FIELD(c, a);
    NEED_FIELD(c, b);
    NEED_FIELD(c, hhmm);
    NEED_FIELD(c, sy);
    NEED_FIELD(c, sm);
    NEED_FIELD(c, sd);
    if (!parse_num(a, &epoch)) return AMITY_LINE_BAD;
    if (!parse_num(b, &off)) return AMITY_LINE_BAD;
    if (!parse_num(sy, &y)) return AMITY_LINE_BAD;
    if (!parse_num(sm, &m)) return AMITY_LINE_BAD;
    if (!parse_num(sd, &d)) return AMITY_LINE_BAD;
    if (y < 1970 || y > 2100) return AMITY_LINE_BAD;
    if (m < 1 || m > 12) return AMITY_LINE_BAD;
    if (d < 1 || d > 31) return AMITY_LINE_BAD;

    r = parse_hhmm(hhmm, &hh, &mi);
    if (r < 0) return AMITY_LINE_BAD;
    if (r == 1) alarmOn = 1;

    /* ALARM никогда не ставит часы: синхронизация — только от первого
       корректного TIME за запуск.  Настройки будильника применены выше —
       но не поверх незавершённой правки (alarmEditActive/alarmDirty). */
    if (!s->alarmEditActive && !s->alarmDirty) {
        s->alarmEnabled = alarmOn;
        s->alarmHour = hh;
        s->alarmMin = mi;
        s->alarmDateY = (int)y;
        s->alarmDateM = (int)m;
        s->alarmDateD = (int)d;

        sFlags |= AMITY_PF_SAVE_ALARM;
    }
    return AMITY_LINE_OK;
}

/* CAL_BEGIN|<year>|<month> */
static int cmd_cal_begin(AmityState *s, Cursor *c)
{
    char a[16], b[16];
    long y, m;

    NEED_FIELD(c, a);
    NEED_FIELD(c, b);
    if (!parse_num(a, &y) || !parse_num(b, &m)) return AMITY_LINE_BAD;
    if (y < 1970 || y > 2100 || m < 1 || m > 12) return AMITY_LINE_BAD;

    s->calYear = (int)y;
    s->calMonth = (int)m;
    s->calCount = 0;
    s->calSelectedDay = 1;
    s->calLoading = 1;
    return AMITY_LINE_OK;
}

/* CAL_DAY|<day>|<текст> — текст берётся как остаток строки, '|' допустим */
static int cmd_cal_day(AmityState *s, Cursor *c)
{
    char a[16], text[AMITY_MAX_FIELD + 1];
    long d;
    int r;
    AmityCalItem *it;

    NEED_FIELD(c, a);
    if (!parse_num(a, &d)) return AMITY_LINE_BAD;
    if (d < 1 || d > 31) return AMITY_LINE_BAD;

    r = rest_field(c, text, sizeof text);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) text[0] = 0;

    if (s->calCount >= AMITY_MAX_CAL) return AMITY_LINE_OK;   /* лишнее молча отбрасываем */
    it = &s->cal[s->calCount];
    it->year = s->calYear;
    it->month = s->calMonth;
    it->day = (int)d;
    set_str(it->text, (int)sizeof it->text, text);
    s->calCount++;
    return AMITY_LINE_OK;
}

/* CAL_END */
static int cmd_cal_end(AmityState *s)
{
    int i, best = -1;

    s->calLoading = 0;
    for (i = 0; i < s->calCount; i++) {
        if (s->cal[i].year != s->calYear || s->cal[i].month != s->calMonth) continue;
        if (s->cal[i].day == s->calSelectedDay) return AMITY_LINE_OK;
    }
    for (i = 0; i < s->calCount; i++) {
        if (s->cal[i].year != s->calYear || s->cal[i].month != s->calMonth) continue;
        if (best < 0 || s->cal[i].day < best) best = s->cal[i].day;
    }
    if (best > 0) s->calSelectedDay = best;
    return AMITY_LINE_OK;
}

/* MACROS_BEGIN|<count> */
static int cmd_macros_begin(AmityState *s, Cursor *c)
{
    char a[16];
    long n;

    NEED_FIELD(c, a);
    if (!parse_num(a, &n)) return AMITY_LINE_BAD;
    if (n < 0 || n > AMITY_MAX_MACROS) return AMITY_LINE_BAD;
    s->macroCount = 0;
    return AMITY_LINE_OK;
}

/* MACRO_DEF|<id>|<подпись>|<icon>
   Подпись может быть пустой. Иконка — последнее поле, поэтому подпись
   читается как остаток строки и отделяется по последнему '|'. */
static int cmd_macro_def(AmityState *s, Cursor *c)
{
    char a[16], tail[AMITY_MAX_FIELD + 1];
    long id;
    int r, icon = 0, labelLen;
    char *bar;
    AmityMacro *m;

    NEED_FIELD(c, a);
    if (!parse_num(a, &id)) return AMITY_LINE_BAD;
    if (id < 0 || id > 99999) return AMITY_LINE_BAD;

    r = rest_field(c, tail, sizeof tail);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) tail[0] = 0;

    bar = strrchr(tail, '|');
    labelLen = (int)strlen(tail);
    if (bar) {
        icon = icon_from_name(bar + 1);
        labelLen = (int)(bar - tail);
    }

    if (s->macroCount >= AMITY_MAX_MACROS) return AMITY_LINE_OK;
    m = &s->macros[s->macroCount];
    m->id = (int)id;
    m->icon = icon;
    if (labelLen >= (int)sizeof m->label) labelLen = (int)sizeof m->label - 1;
    memcpy(m->label, tail, (size_t)labelLen);
    m->label[labelLen] = 0;
    s->macroCount++;
    return AMITY_LINE_OK;
}

/* MACRO_RESULT|<id>|<ok|error>|<текст> */
static int cmd_macro_result(AmityState *s, Cursor *c)
{
    char a[16], st[16], text[AMITY_MAX_FIELD + 1];
    long id;
    int r;

    NEED_FIELD(c, a);
    NEED_FIELD(c, st);
    if (!parse_num(a, &id)) return AMITY_LINE_BAD;

    r = rest_field(c, text, sizeof text);
    if (r < 0) return AMITY_LINE_FIELD_LONG;

    s->macroResult = (strcmp(st, "ok") == 0) ? 0 : 1;
    s->macroResultId = (int)id;
    s->macroResultTick = GetTickCount();
    return AMITY_LINE_OK;
}

/* WELCOME|AmityLink|1|<имя ПК>|<port> */
static int cmd_welcome(AmityState *s, Cursor *c)
{
    char app[32], ver[16], name[64], port[16];
    long v;

    NEED_FIELD(c, app);
    NEED_FIELD(c, ver);
    NEED_FIELD(c, name);
    NEED_FIELD(c, port);
    if (!parse_num(ver, &v)) return AMITY_LINE_BAD;
    set_str(s->hostName, (int)sizeof s->hostName, name);
    sFlags |= AMITY_PF_WELCOME;
    return AMITY_LINE_OK;
}

/* PONG|<tick>|<epoch> — ответ на наш PING: только замер задержки.  Часы
   PONG не трогает: синхронизация — строго от первого корректного TIME
   за запуск (docs/protocol.md). */
static int cmd_pong(AmityState *s, Cursor *c)
{
    char a[16], b[16];
    long tick, epoch;

    NEED_FIELD(c, a);
    NEED_FIELD(c, b);
    if (!parse_num(a, &tick) || !parse_num(b, &epoch)) return AMITY_LINE_BAD;
    if (epoch < 0) return AMITY_LINE_BAD;
    /* Задержка считается только по ответу на наш же PING; иначе это
       чужой PONG и мерить нечего. */
    if (sPingSentTick && tick == sPingSentSeq) {
        s->latencyMs = (int)(GetTickCount() - sPingSentTick);
        sPingSentTick = 0;
    }
    return AMITY_LINE_OK;
}

/* PING|<tick>|<epoch> — по спецификации его шлёт клиент, но если хост
   прислал свой PING, отвечаем PONG тем же tick. */
static int cmd_ping(Cursor *c)
{
    char a[16], b[16];
    long tick, epoch;

    NEED_FIELD(c, a);
    NEED_FIELD(c, b);
    if (!parse_num(a, &tick) || !parse_num(b, &epoch)) return AMITY_LINE_BAD;
    (void)epoch;
    sPingTick = tick;
    sFlags |= AMITY_PF_PING;
    return AMITY_LINE_OK;
}

/* FEATURE|1 — согласование расширений v102.  Клиент шлёт FEATURE|1 сразу
   после WELCOME; хост отвечает тем же FEATURE|1, и только тогда клиент
   считает расширения включёнными и шлёт PLAYER/CAL_EVENTS_REQ/NOTE_*. */
static int cmd_feature(AmityState *s, Cursor *c)
{
    char a[16];
    long v;

    NEED_FIELD(c, a);
    if (!parse_num(a, &v)) return AMITY_LINE_BAD;
    if (v != 1) return AMITY_LINE_BAD;
    s->featureOn = 1;
    sFlags |= AMITY_PF_FEATURE;
    return AMITY_LINE_OK;
}

/* FILES|1 — согласование передачи файлов (хост v103).  Клиент шлёт FILES|1
   сразу после WELCOME; хост отвечает тем же FILES|1, и только тогда клиент
   принимает FILE_OFFER/FILE_UPLOAD/FILE_RESULT и предлагает файлы FILE_SEND.
   Обрыв соединения сбрасывает признак (это делает main.cpp). */
static int cmd_files(AmityState *s, Cursor *c)
{
    char a[16];
    long v;

    NEED_FIELD(c, a);
    if (!parse_num(a, &v)) return AMITY_LINE_BAD;
    if (v != 1) return AMITY_LINE_BAD;
    s->filesOn = 1;
    sFlags |= AMITY_PF_FILES;
    return AMITY_LINE_OK;
}

/* FILE_OFFER|<token>|<file|update>|<size>|<sha256>|<name>
   ПК предлагает файл; планшет начинает приём только по локальному нажатию.
   Игнорируется без FILES|1 и во время работающего сеанса (ядро односеансное). */
static int cmd_file_offer(AmityState *s, Cursor *c)
{
    char tok[40], kind[16], size[16], sha[80], name[AMITY_MAX_FIELD + 1];
    long sizeV;
    int r, k;

    if (!s->filesOn) return AMITY_LINE_OK;   /* согласования не было — мимо */
    if (s->ftBusy) return AMITY_LINE_OK;     /* один сеанс передачи за раз */

    NEED_FIELD(c, tok);
    NEED_FIELD(c, kind);
    NEED_FIELD(c, size);
    NEED_FIELD(c, sha);
    r = next_field(c, name, (int)sizeof name);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) name[0] = 0;

    if (!is_hex(tok, 32)) return AMITY_LINE_BAD;
    if (strcmp(kind, "file") == 0) k = AMITY_OFFER_KIND_FILE;
    else if (strcmp(kind, "update") == 0) k = AMITY_OFFER_KIND_UPDATE;
    else return AMITY_LINE_BAD;
    if (!parse_num(size, &sizeV)) return AMITY_LINE_BAD;
    if (sizeV < 0 || (unsigned long)sizeV > AMITY_FT_SIZE_MAX) return AMITY_LINE_BAD;
    if (!is_hex(sha, 64)) return AMITY_LINE_BAD;
    if (!name[0] || (int)strlen(name) > 63) return AMITY_LINE_BAD;
    if (strchr(name, '/') || strchr(name, '\\')) return AMITY_LINE_BAD;
    if (k == AMITY_OFFER_KIND_UPDATE && sizeV < 1) return AMITY_LINE_BAD;

    s->offerKind = k;
    set_str(s->offerToken, (int)sizeof s->offerToken, tok);
    set_str(s->offerName, (int)sizeof s->offerName, name);
    s->offerSize = (unsigned long)sizeV;
    set_str(s->offerSha, (int)sizeof s->offerSha, sha);
    return AMITY_LINE_OK;
}

/* FILE_UPLOAD|<id>|<token> — ПК разрешил отправку нашего файла.  Ответ на
   FILE_SEND.  Если предложения нет или id чужой — токен не пропадает у
   хоста: main.cpp ответит FILE_RESULT|declined (флаг AMITY_PF_FT_REJECT). */
static int cmd_file_upload(AmityState *s, Cursor *c)
{
    char a[16], tok[40];
    long id;

    if (!s->filesOn) return AMITY_LINE_OK;
    NEED_FIELD(c, a);
    NEED_FIELD(c, tok);
    if (!parse_num(a, &id)) return AMITY_LINE_BAD;
    if (!is_hex(tok, 32)) return AMITY_LINE_BAD;
    if (!s->putPending || s->putId != (int)id) {
        set_str(s->putRejectToken, (int)sizeof s->putRejectToken, tok);
        sFlags |= AMITY_PF_FT_REJECT;
        return AMITY_LINE_OK;
    }
    set_str(s->putToken, (int)sizeof s->putToken, tok);
    sFlags |= AMITY_PF_FT_UPLOAD;
    return AMITY_LINE_OK;
}

/* FILE_RESULT|<id|token>|<ok|error|declined>|<текст>
   Два применения:
   - итог нашего FILE_SEND: первое поле — номер отправки (ПК может отказать
     до выдачи токена) или токен из FILE_UPLOAD;
   - отзыв входящего предложения: первое поле — токен полученного
     FILE_OFFER, предложение снимается (HostCore.RevokeOffer). */
static int cmd_file_result(AmityState *s, Cursor *c)
{
    char idf[40], st[16], text[AMITY_MAX_FIELD + 1];
    int r, idLen;
    long idV;

    if (!s->filesOn) return AMITY_LINE_OK;
    NEED_FIELD(c, idf);
    NEED_FIELD(c, st);
    idLen = (int)strlen(idf);
    if (!is_hex(idf, 32) && !is_digits(idf, idLen)) return AMITY_LINE_BAD;
    r = rest_field(c, text, sizeof text);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) text[0] = 0;

    /* итог нашей отправки: токен из FILE_UPLOAD или номер FILE_SEND */
    if (s->putPending || s->putToken[0]) {
        int match = 0;
        if (is_hex(idf, 32) && s->putToken[0] &&
            strcmp(idf, s->putToken) == 0) match = 1;
        if (!match && s->putPending && is_digits(idf, idLen) &&
            parse_num(idf, &idV) && s->putId == (int)idV) match = 1;
        if (match) {
            if (strcmp(st, "ok") == 0) s->putResult = 0;
            else if (strcmp(st, "error") == 0) s->putResult = 1;
            else if (strcmp(st, "declined") == 0) s->putResult = 2;
            else return AMITY_LINE_BAD;
            set_str(s->putResultText, (int)sizeof s->putResultText, text);
            s->putDone = 1;
            sFlags |= AMITY_PF_FT_RESULT;
            return AMITY_LINE_OK;
        }
    }

    /* отзыв входящего предложения: токен FILE_OFFER */
    if (s->offerToken[0] && is_hex(idf, 32) &&
        strcmp(idf, s->offerToken) == 0) {
        s->offerToken[0] = 0;
        s->offerName[0] = 0;
        s->offerKind = AMITY_OFFER_KIND_FILE;
        s->offerSize = 0;
        s->offerSha[0] = 0;
        s->updReady = 0;
        s->updVersion = 0;
        sFlags |= AMITY_PF_FT_OFFER_GONE;
        return AMITY_LINE_OK;
    }
    return AMITY_LINE_OK;
}

/* WX|<0|1>|<температура текстом>|<состояние CP1251 <=47> */
static int cmd_wx(AmityState *s, Cursor *c)
{
    char v[16], temp[AMITY_MAX_FIELD + 1], cond[AMITY_MAX_FIELD + 1];
    long valid;
    int r, len;

    NEED_FIELD(c, v);
    NEED_FIELD(c, temp);
    if (!parse_num(v, &valid)) return AMITY_LINE_BAD;
    if (valid != 0 && valid != 1) return AMITY_LINE_BAD;

    r = rest_field(c, cond, sizeof cond);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) cond[0] = 0;
    len = (int)strlen(cond);
    if (!fits(len, 47)) return AMITY_LINE_FIELD_LONG;

    len = (int)strlen(temp);
    if (!fits(len, 11)) return AMITY_LINE_FIELD_LONG;

    s->weatherValid = (int)valid;
    set_str(s->weatherTemp, (int)sizeof s->weatherTemp, temp);
    set_str(s->weatherText, (int)sizeof s->weatherText, cond);
    return AMITY_LINE_OK;
}

/* NEWS_BEGIN — начать каскад; основной список не трогаем до NEWS_END. */
static int cmd_news_begin(AmityState *s)
{
    (void)s;
    sNewsStageCount = 0;
    sNewsStaging = 1;
    return AMITY_LINE_OK;
}

/* NEWS_ITEM|<title <=95>|<source <=31>|<HH:MM или пусто> */
static int cmd_news_item(Cursor *c)
{
    char title[AMITY_MAX_FIELD + 1], src[AMITY_MAX_FIELD + 1], wh[AMITY_MAX_FIELD + 1];
    int r, len;
    AmityNewsItem *it;

    if (!sNewsStaging) return AMITY_LINE_OK;   /* вне каскада — игнорируем */

    NEED_FIELD(c, title);
    NEED_FIELD(c, src);
    r = next_field(c, wh, (int)sizeof wh);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) wh[0] = 0;

    len = (int)strlen(title);
    if (!fits(len, 95)) return AMITY_LINE_FIELD_LONG;
    len = (int)strlen(src);
    if (!fits(len, 31)) return AMITY_LINE_FIELD_LONG;
    len = (int)strlen(wh);
    if (!fits(len, 7)) return AMITY_LINE_FIELD_LONG;

    if (sNewsStageCount >= AMITY_MAX_NEWS) return AMITY_LINE_OK;
    it = &sNewsStage[sNewsStageCount];
    set_str(it->title, (int)sizeof it->title, title);
    set_str(it->source, (int)sizeof it->source, src);
    set_str(it->when, (int)sizeof it->when, wh);
    sNewsStageCount++;
    return AMITY_LINE_OK;
}

/* NEWS_REF|<row>|<32 hex id> — id строки ленты (хост v105), в том же
   каскаде NEWS_BEGIN/END.  Открывает чтение новости NEWS_OPEN|<id>|<page>. */
static int cmd_news_ref(Cursor *c)
{
    char a[16], id[40];
    long row;

    if (!sNewsStaging) return AMITY_LINE_OK;   /* вне каскада — игнорируем */

    NEED_FIELD(c, a);
    NEED_FIELD(c, id);
    if (!parse_num(a, &row)) return AMITY_LINE_BAD;
    if (row < 0 || row >= AMITY_MAX_NEWS) return AMITY_LINE_BAD;
    if (!is_hex(id, 32)) return AMITY_LINE_BAD;
    set_str(sNewsIdStage[(int)row], 33, id);
    return AMITY_LINE_OK;
}

/* NEWS_END — атомарный ввод каскада в состояние. */
static int cmd_news_end(AmityState *s)
{
    int i;

    if (sNewsStaging) {
        for (i = 0; i < sNewsStageCount && i < AMITY_MAX_NEWS; i++) {
            s->news[i] = sNewsStage[i];
            set_str(s->newsId[i], 33, sNewsIdStage[i]);
        }
        s->newsCount = sNewsStageCount;
        sNewsStaging = 0;
        sNewsStageCount = 0;
    }
    return AMITY_LINE_OK;
}

/* DETAILS|1 — согласование детальных страниц (хост v105).  Клиент шлёт
   DETAILS|1 после WELCOME; хост отвечает тем же DETAILS|1 только клиентам
   >= 105, и только тогда клиент открывает прогноз по часам, чтение новостей
   и шлёт ALARM_SET.  Обрыв соединения сбрасывает признак (main.cpp). */
static int cmd_details(AmityState *s, Cursor *c)
{
    char a[16];
    long v;

    NEED_FIELD(c, a);
    if (!parse_num(a, &v)) return AMITY_LINE_BAD;
    if (v != 1) return AMITY_LINE_BAD;
    s->detailsOn = 1;
    sFlags |= AMITY_PF_DETAILS;
    return AMITY_LINE_OK;
}

/* WX_DETAIL_BEGIN|<count 0..8> — начать каскад прогноза по часам.  Слоты
   входят в состояние целиком на WX_DETAIL_END. */
static int cmd_wx_detail_begin(AmityState *s, Cursor *c)
{
    char a[16];
    long n;
    int i;

    if (!s->detailsOn) return AMITY_LINE_OK;   /* согласования не было — мимо */
    NEED_FIELD(c, a);
    if (!parse_num(a, &n)) return AMITY_LINE_BAD;
    if (n < 0 || n > AMITY_MAX_WX_SLOTS) return AMITY_LINE_BAD;
    sWxStageTotal = (int)n;
    sWxStageCount = 0;
    sWxStaging = 1;
    for (i = 0; i < AMITY_MAX_WX_SLOTS; i++) {
        sWxStage[i].valid = 0;
        sWxStage[i].day = 0;
        sWxStage[i].hour = 0;
        sWxStage[i].tempC = 0;
        sWxStage[i].wmo = 0;
    }
    return AMITY_LINE_OK;
}

/* WX_SLOT|<day 0|1>|<hour 0|6|12|18>|<C>|<WMO>
   Слот кладётся по своей позиции (day*4 + hour/6), а не в порядке
   прибытия: частичный набор из хоста всё равно встанет на свои места. */
static int cmd_wx_slot(AmityState *s, Cursor *c)
{
    char d[16], h[16], t[16], w[16];
    long day, hour, temp, wmo;
    AmityWxSlot *slot;

    if (!s->detailsOn) return AMITY_LINE_OK;
    if (!sWxStaging) return AMITY_LINE_OK;      /* вне каскада — игнорируем */
    NEED_FIELD(c, d);
    NEED_FIELD(c, h);
    NEED_FIELD(c, t);
    NEED_FIELD(c, w);
    if (!parse_num(d, &day) || !parse_num(h, &hour)) return AMITY_LINE_BAD;
    if (!parse_num(t, &temp)) return AMITY_LINE_BAD;
    if (!parse_num(w, &wmo)) return AMITY_LINE_BAD;
    if (day != 0 && day != 1) return AMITY_LINE_BAD;
    if (hour != 0 && hour != 6 && hour != 12 && hour != 18) return AMITY_LINE_BAD;
    if (temp < -99 || temp > 99) return AMITY_LINE_BAD;
    if (wmo < 0 || wmo > 99) return AMITY_LINE_BAD;
    slot = &sWxStage[day * 4 + hour / 6];
    if (!slot->valid) sWxStageCount++;          /* уникальных слотов в наборе */
    slot->valid = 1;
    slot->day = (int)day;
    slot->hour = (int)hour;
    slot->tempC = (int)temp;
    slot->wmo = (int)wmo;
    return AMITY_LINE_OK;
}

/* WX_DETAIL_END — атомарный ввод каскада в состояние. */
static int cmd_wx_detail_end(AmityState *s)
{
    int i;

    if (!s->detailsOn) return AMITY_LINE_OK;
    if (sWxStaging) {
        for (i = 0; i < AMITY_MAX_WX_SLOTS; i++)
            s->wxSlots[i] = sWxStage[i];
        s->wxDetailValid = 1;
        s->wxDetailLoading = 0;
        sWxStaging = 0;
        sWxStageCount = 0;
        sWxStageTotal = 0;
        sFlags |= AMITY_PF_WX_DETAIL;
    }
    return AMITY_LINE_OK;
}

/* NEWS_TEXT_BEGIN|<id 32 hex>|<page 0-based>|<total pages>|<full|summary|none>
   total 0 — текст недоступен (страница не читается).  Ответ на чужой
   запрос (читатель уже перелистнул или открыл другую новость) молча
   отбрасывается по id. */
static int cmd_news_text_begin(AmityState *s, Cursor *c)
{
    char id[40], p[16], tp[16], kd[16];
    long page, total;

    if (!s->detailsOn) return AMITY_LINE_OK;
    NEED_FIELD(c, id);
    NEED_FIELD(c, p);
    NEED_FIELD(c, tp);
    NEED_FIELD(c, kd);
    if (!is_hex(id, 32)) return AMITY_LINE_BAD;
    if (!parse_num(p, &page) || !parse_num(tp, &total)) return AMITY_LINE_BAD;
    if (page < 0) return AMITY_LINE_BAD;          /* страницы с нуля, как в NEWS_OPEN */
    if (total < 0 || total > 999) return AMITY_LINE_BAD;
    if (strcmp(kd, "full") != 0 && strcmp(kd, "summary") != 0 &&
        strcmp(kd, "none") != 0) return AMITY_LINE_BAD;

    if (s->newsReaderId[0] && strcmp(id, s->newsReaderId) != 0)
        return AMITY_LINE_OK;                   /* ответ на чужой запрос */

    set_str(sNewsTextStageId, (int)sizeof sNewsTextStageId, id);
    sNewsTextStagePage = (int)page;             /* 0-based, как в NEWS_OPEN */
    sNewsTextStagePages = (int)total;
    sNewsTextStageKind = (strcmp(kd, "full") == 0) ? 2 :
                         (strcmp(kd, "summary") == 0) ? 1 : 0;
    sNewsTextStageCount = 0;
    sNewsTextStaging = 1;
    return AMITY_LINE_OK;
}

/* NEWS_TEXT_LINE|<чистый текст <=76> — строка страницы текста. */
static int cmd_news_text_line(Cursor *c)
{
    char text[AMITY_MAX_FIELD + 1];
    int r, len;

    if (!sNewsTextStaging) return AMITY_LINE_OK;
    r = rest_field(c, text, sizeof text);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) text[0] = 0;
    len = (int)strlen(text);
    if (!fits(len, 76)) return AMITY_LINE_FIELD_LONG;
    if (sNewsTextStageCount < AMITY_MAX_NEWS_TEXT)
        set_str(sNewsTextStageLines[sNewsTextStageCount], 80, text);
    sNewsTextStageCount++;
    return AMITY_LINE_OK;
}

/* NEWS_TEXT_END — атомарный ввод текста в состояние. */
static int cmd_news_text_end(AmityState *s)
{
    int i;

    if (!s->detailsOn) return AMITY_LINE_OK;
    if (!sNewsTextStaging) return AMITY_LINE_OK;
    sNewsTextStaging = 0;
    if (!s->newsReaderId[0] || strcmp(sNewsTextStageId, s->newsReaderId) != 0)
        return AMITY_LINE_OK;                   /* чужой ответ не применяем */

    s->newsReaderPage = sNewsTextStagePage + 1;   /* wire 0-based, на экране с 1 */
    s->newsReaderPages = sNewsTextStagePages;
    s->newsReaderKind = sNewsTextStageKind;
    s->newsReaderCount = sNewsTextStageCount;
    for (i = 0; i < AMITY_MAX_NEWS_TEXT; i++)
        set_str(s->newsReaderLines[i], 80, sNewsTextStageLines[i]);
    s->newsReaderLoading = 0;
    sFlags |= AMITY_PF_NEWS_TEXT;
    return AMITY_LINE_OK;
}

/* ALARM_SET_ACK|<ok|error> — итог отправки будильника (хост v105).
   ok снимает escrow, только если это ответ на текущие значения: свежая
   правка, сохранённая после отправки ALARM_SET, не должна быть зачищена
   старым ACK (alarmResend поднимает повторную отправку в main.cpp).
   error — хост не принял правку: escrow держится, повторная отправка
   произойдёт при следующем DETAILS|1 после переподключения (идемпотентная
   установка тех же значений); правка не теряется и не затирается чужим
   snapshot. */
static int cmd_alarm_set_ack(AmityState *s, Cursor *c)
{
    char st[16];

    NEED_FIELD(c, st);
    s->alarmInFlight = 0;               /* отправка завершена ответом хоста */
    if (strcmp(st, "ok") == 0) {
        if (s->alarmSentHour == s->alarmHour &&
            s->alarmSentMin == s->alarmMin &&
            s->alarmSentEnabled == (s->alarmEnabled ? 1 : 0)) {
            s->alarmSyncState = 0;
            s->alarmDirty = 0;
            s->alarmResend = 0;
        } else {
            /* ACK на устаревшие значения: правка новее ушедшей, escrow
               держится до отправки текущих (main.cpp перешлёт по resend) */
            s->alarmSyncState = 1;
            s->alarmResend = 1;
        }
    } else if (strcmp(st, "error") == 0) {
        s->alarmSyncState = 1;
        s->alarmResend = 0;             /* хост не принял: не долбим, ждём DETAILS|1 */
    } else {
        return AMITY_LINE_BAD;
    }
    sFlags |= AMITY_PF_ALARM_ACK;
    return AMITY_LINE_OK;
}

/* PLAYBACK|<generation 0..2147483647>|<playing 0|1>|<elapsedSec>|
   <durationSec>|<seekable 0|1>|<title CP1251 <=95>; пустой title — нет трека */
static int cmd_playback(AmityState *s, Cursor *c)
{
    char gen[16], pl[16], el[16], du[16], sk[16], title[AMITY_MAX_FIELD + 1];
    long g, playing, elapsed, duration, seekable;
    int r, len;

    NEED_FIELD(c, gen);
    NEED_FIELD(c, pl);
    NEED_FIELD(c, el);
    NEED_FIELD(c, du);
    NEED_FIELD(c, sk);
    if (!parse_u31(gen, &g)) return AMITY_LINE_BAD;
    if (!parse_num(pl, &playing)) return AMITY_LINE_BAD;
    if (!parse_num(el, &elapsed)) return AMITY_LINE_BAD;
    if (!parse_num(du, &duration)) return AMITY_LINE_BAD;
    if (!parse_num(sk, &seekable)) return AMITY_LINE_BAD;
    if (playing != 0 && playing != 1) return AMITY_LINE_BAD;
    if (seekable != 0 && seekable != 1) return AMITY_LINE_BAD;
    if (elapsed < 0 || duration < 0) return AMITY_LINE_BAD;

    r = rest_field(c, title, sizeof title);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) title[0] = 0;
    len = (int)strlen(title);
    if (!fits(len, 95)) return AMITY_LINE_FIELD_LONG;

    s->trackGen = (unsigned long)g;
    s->trackPlaying = (int)playing;
    s->trackPosSec = (int)elapsed;
    s->trackLenSec = (int)duration;
    s->trackSeekable = (int)seekable;
    if (title[0]) {
        set_str(s->track, (int)sizeof s->track, title);
        s->trackValid = 1;
    } else {
        s->trackValid = 0;
        s->track[0] = 0;
    }
    return AMITY_LINE_OK;
}

/* CAL_EVENTS_BEGIN|<year>|<month>|<day>|<offset>|<total> */
static int cmd_cal_events_begin(AmityState *s, Cursor *c)
{
    char a[16], b[16], d[16], o[16], t[16];
    long y, m, day, off, total;

    NEED_FIELD(c, a);
    NEED_FIELD(c, b);
    NEED_FIELD(c, d);
    NEED_FIELD(c, o);
    NEED_FIELD(c, t);
    if (!parse_num(a, &y) || !parse_num(b, &m) || !parse_num(d, &day)) return AMITY_LINE_BAD;
    if (!parse_num(o, &off) || !parse_num(t, &total)) return AMITY_LINE_BAD;
    if (y < 1970 || y > 2100 || m < 1 || m > 12) return AMITY_LINE_BAD;
    if (day < 1 || day > 31) return AMITY_LINE_BAD;
    if (off < 0 || total < 0) return AMITY_LINE_BAD;

    s->calEventsYear = (int)y;
    s->calEventsMonth = (int)m;
    s->calEventsDay = (int)day;
    s->calEventsOffset = (int)off;
    s->calEventsTotal = (int)total;
    s->calEventsCount = 0;
    s->calEventsLoading = 1;
    return AMITY_LINE_OK;
}

/* CAL_EVENT|<текст <=71> — текст как остаток строки, '|' допустим */
static int cmd_cal_event(AmityState *s, Cursor *c)
{
    char text[AMITY_MAX_FIELD + 1];
    int r, len;

    r = rest_field(c, text, sizeof text);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) text[0] = 0;
    len = (int)strlen(text);
    if (!fits(len, 71)) return AMITY_LINE_FIELD_LONG;

    if (s->calEventsCount < AMITY_MAX_CAL_EVENTS)
        set_str(s->calEvents[s->calEventsCount], 72, text);
    s->calEventsCount++;
    return AMITY_LINE_OK;
}

/* CAL_EVENTS_END */
static int cmd_cal_events_end(AmityState *s)
{
    s->calEventsLoading = 0;
    return AMITY_LINE_OK;
}

/* NOTE_RESULT|<id>|<ok|error>|<текст> */
static int cmd_note_result(AmityState *s, Cursor *c)
{
    char a[16], st[16], text[AMITY_MAX_FIELD + 1];
    long id;
    int r;

    NEED_FIELD(c, a);
    NEED_FIELD(c, st);
    if (!parse_num(a, &id)) return AMITY_LINE_BAD;
    if (id < 1) return AMITY_LINE_BAD;

    r = rest_field(c, text, sizeof text);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) text[0] = 0;

    s->noteResult = (strcmp(st, "ok") == 0) ? 0 : 1;
    s->noteResultId = (int)id;
    set_str(s->noteResultText, (int)sizeof s->noteResultText, text);
    return AMITY_LINE_OK;
}

/* ---------- вход ---------- */

int proto_handle_line(AmityState *s, const char *line)
{
    char work[AMITY_MAX_LINE + 1];
    char cmd[24];
    int len, r;
    Cursor c;

    if (!line) return AMITY_LINE_BAD;
    len = (int)strlen(line);
    /* отбрасываем \r\n и хвостовые пробелы */
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                       line[len - 1] == ' ' || line[len - 1] == '\t'))
        len--;
    if (len > AMITY_MAX_LINE) return AMITY_LINE_FIELD_LONG;
    if (len == 0) return AMITY_LINE_EMPTY;

    memcpy(work, line, (size_t)len);
    work[len] = 0;

    c.p = work;
    c.done = 0;
    r = next_field(&c, cmd, (int)sizeof cmd);
    if (r < 0) return AMITY_LINE_FIELD_LONG;
    if (r == 0) return AMITY_LINE_EMPTY;
    if (!cmd[0]) return AMITY_LINE_BAD;

    if (strcmp(cmd, "TIME") == 0) return cmd_time(s, &c);
    if (strcmp(cmd, "ALARM") == 0) return cmd_alarm(s, &c);
    if (strcmp(cmd, "CAL_BEGIN") == 0) return cmd_cal_begin(s, &c);
    if (strcmp(cmd, "CAL_DAY") == 0) return cmd_cal_day(s, &c);
    if (strcmp(cmd, "CAL_END") == 0) return cmd_cal_end(s);
    if (strcmp(cmd, "CAL_EVENTS_BEGIN") == 0) return cmd_cal_events_begin(s, &c);
    if (strcmp(cmd, "CAL_EVENT") == 0) return cmd_cal_event(s, &c);
    if (strcmp(cmd, "CAL_EVENTS_END") == 0) return cmd_cal_events_end(s);
    if (strcmp(cmd, "MACROS_BEGIN") == 0) return cmd_macros_begin(s, &c);
    if (strcmp(cmd, "MACRO_DEF") == 0) return cmd_macro_def(s, &c);
    if (strcmp(cmd, "MACROS_END") == 0) return AMITY_LINE_OK;
    if (strcmp(cmd, "MACRO_RESULT") == 0) return cmd_macro_result(s, &c);
    if (strcmp(cmd, "WELCOME") == 0) return cmd_welcome(s, &c);
    if (strcmp(cmd, "PONG") == 0) return cmd_pong(s, &c);
    if (strcmp(cmd, "PING") == 0) return cmd_ping(&c);
    if (strcmp(cmd, "FEATURE") == 0) return cmd_feature(s, &c);
    if (strcmp(cmd, "FILES") == 0) return cmd_files(s, &c);
    if (strcmp(cmd, "FILE_OFFER") == 0) return cmd_file_offer(s, &c);
    if (strcmp(cmd, "FILE_UPLOAD") == 0) return cmd_file_upload(s, &c);
    if (strcmp(cmd, "FILE_RESULT") == 0) return cmd_file_result(s, &c);
    if (strcmp(cmd, "WX") == 0) return cmd_wx(s, &c);
    if (strcmp(cmd, "NEWS_BEGIN") == 0) return cmd_news_begin(s);
    if (strcmp(cmd, "NEWS_ITEM") == 0) return cmd_news_item(&c);
    if (strcmp(cmd, "NEWS_REF") == 0) return cmd_news_ref(&c);
    if (strcmp(cmd, "NEWS_END") == 0) return cmd_news_end(s);
    if (strcmp(cmd, "DETAILS") == 0) return cmd_details(s, &c);
    if (strcmp(cmd, "WX_DETAIL_BEGIN") == 0) return cmd_wx_detail_begin(s, &c);
    if (strcmp(cmd, "WX_SLOT") == 0) return cmd_wx_slot(s, &c);
    if (strcmp(cmd, "WX_DETAIL_END") == 0) return cmd_wx_detail_end(s);
    if (strcmp(cmd, "NEWS_TEXT_BEGIN") == 0) return cmd_news_text_begin(s, &c);
    if (strcmp(cmd, "NEWS_TEXT_LINE") == 0) return cmd_news_text_line(&c);
    if (strcmp(cmd, "NEWS_TEXT_END") == 0) return cmd_news_text_end(s);
    if (strcmp(cmd, "ALARM_SET_ACK") == 0) return cmd_alarm_set_ack(s, &c);
    if (strcmp(cmd, "PLAYBACK") == 0) return cmd_playback(s, &c);
    if (strcmp(cmd, "NOTE_RESULT") == 0) return cmd_note_result(s, &c);

    return AMITY_LINE_UNKNOWN;
}
