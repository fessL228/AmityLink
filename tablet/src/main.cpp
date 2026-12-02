/* AmityLink — клиент планшета Mitsubishi AMiTY VP (Windows 95).

   Экран рисует render.cpp, сеть ведёт net.cpp, строки протокола разбирает
   proto.cpp. Здесь только оконная оболочка, таймер и связка «событие экрана
   -> строка протокола», а также локальные часы и будильник, которые
   работают и без хоста. */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <commdlg.h>
#include "render.h"
#include "net.h"
#include "proto.h"
#include "store.h"
#include "notes.h"
#include "file_transfer.h"
#include "sha256.h"
#include "alarm_sound.h"

#define AMITY_CLASS   "AmityLinkWnd"
#define TIMER_TICK    1
#define TICK_MS       100     /* шаг сетевой логики и перерисовки */
#define PING_MS       3000
#define SNOOZE_SEC    300

/* Таймаут запросов детальных страниц (хост v105): если хост объявил
   DETAILS|1, но не ответил на WX_DETAIL_REQ / NEWS_OPEN (нет прогноза,
   сбой чтения статьи), загрузка снимается, чтобы экран не висел на
   «Загрузка…» и не рисовал пустой кадр вечно. */
#define DETAIL_LOAD_TIMEOUT_MS 12000

/* Заметки: 8000 байт холста уходят 50 кусками по 160 байт (320 hex-цифр). */
#define NOTE_CHUNKS     50
#define NOTE_CHUNK_BYTES (AMITY_NOTE_BYTES / NOTE_CHUNKS)

static const char *TXT_BADLINE  = "\xEE\xF8\xE8\xE1\xEA\xE0 \xE2 \xE4\xE0\xED\xED\xFB\xF5 \xF5\xEE\xF1\xF2\xE0";
static const char *TXT_OFFLINE  = "\xED\xE5\xF2 \xF1\xE2\xFF\xE7\xE8 \xF1 \xF5\xEE\xF1\xF2\xEE\xEC";
static const char *TXT_OPEN_ERR = "\xEE\xF8\xE8\xE1\xEA\xE0 \xEE\xF2\xEA\xF0\xFB\xF2\xE8\xFF";
static const char *TXT_TOOBIG   = "\xF4\xE0\xE9\xEB \xF1\xEB\xE8\xF8\xEA\xEE\xEC \xE1\xEE\xEB\xFC\xF8\xEE\xE9";
static const char *TXT_BADNAME  = "\xED\xE5\xE2\xE5\xF0\xED\xEE\xE5 \xE8\xEC\xFF \xF4\xE0\xE9\xEB\xE0";

static AmityState gState;
static HWND  gWnd;
static DWORD gStartTick;
static DWORD gLastPingTick;
static DWORD gLastSecTick;
static long  gPingSeq;
static int   gWelcomed;              /* WELCOME получен, можно слать MACRO */
static long  gLastRingDay;           /* день последнего срабатывания будильника */
static __int64 gSnoozeUntil;         /* локальные секунды, до которых отложено */

/* Последнее нарисованное состояние: WM_TIMER перерисовывает полный кадр,
   только когда что-то из этого изменилось, а не каждый тик (на 486 кадр
   640x480 дорогой, idle-перерисовка впустую грузила процессор). */
static __int64 sLastPaintSec;
static int     sLastFtState;
static int     sLastConn;
static int     sLastSearch;
static char    sLastError[64];

/* Очередь отправки заметки: NOTE_BEGIN уже ушёл, дальше куски NOTE_DATA и
   NOTE_END.  При обрыве очередь бросается — повторной отправки нет, холст
   остаётся локально. */
static int   gNoteSending;
static int   gNoteId;
static int   gNoteChunk;

/* Стилус на холсте заметок: штрих от нажатия до отпускания.  gPenLost —
   перо ушло за границы холста: чернила не продолжаем, а при возврате новый
   сегмент начинается с точки входа, чтобы не появилась длинная линия от
   края (Win95-драйверы стилуса присылают движение и за пределами окна). */
static int   gPenDown;
static int   gPenLost;
static int   gPenX, gPenY;

/* Передача файлов и обновлений (хост v103).  Сама передача — в ядре
   file_transfer.cpp; здесь только каталог приложения, зеркало состояния
   для экрана и переходы «предложение -> сеанс -> итог». */
static char  gAppDir[MAX_PATH];     /* каталог EXE (загрузчик работает там же) */
static char  gInboxDir[MAX_PATH];   /* <appdir>\INBOX — обычные принятые файлы */
static int   gFtFail;               /* синхронный сбой старта показан на экране */
static int   gFtDismiss;            /* пользователь убрал ошибку/итог с экрана */
static int   gPrevFt;               /* прошлое состояние ядра (переходы) */
static int   gPutSeq;               /* номер FILE_SEND */
static int   gFilesBackPage;        /* страница, с которой вошли в «Файлы» */

/* ---------- утилиты ---------- */

static void setstr(char *dst, int cap, const char *src)
{
    int n;
    if (cap <= 0) return;
    n = (int)strlen(src);
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

static __int64 utc_now(void)
{
    return gState.localSeconds - (__int64)gState.utcOffsetMin * 60;
}

static int weekday_mon(int y, int m, int d)
{
    long z = amity_days_from_civil(y, m, d);
    return (int)((z + 3) % 7);              /* 0 — понедельник */
}

static int days_in_month(int y, int m)
{
    long a = amity_days_from_civil(y, m, 1);
    int ny = y, nm = m + 1;
    long b;
    if (nm > 12) { nm = 1; ny++; }
    b = amity_days_from_civil(ny, nm, 1);
    return (int)(b - a);
}

/* Локальные часы без сети: один якорь от системных часов при старте
   (с фазой в миллисекундах) и дальше монотонный GetTickCount — те же
   приёмы, что у часов после синхронизации TIME (proto.cpp).  GetLocalTime
   в каждом тике на 486 дрожит, и секунды шли неровно. */
static __int64 sLocalBase;
static DWORD   sLocalTick;

static void local_clock_anchor(void)
{
    SYSTEMTIME st;
    DWORD tick;
    GetLocalTime(&st);
    sLocalBase = amity_make_seconds((int)st.wYear, (int)st.wMonth,
                                    (int)st.wDay, (int)st.wHour,
                                    (int)st.wMinute, (int)st.wSecond);
    tick = GetTickCount();
    /* фаза: целая секунда наступает ровно на границе системных часов,
       а не в случайный момент тика таймера */
    sLocalTick = tick - st.wMilliseconds;
}

static __int64 local_clock_now(void)
{
    DWORD elapsed;
    /* DWORD-разность переживает переполнение GetTickCount через 49 суток */
    elapsed = (DWORD)(GetTickCount() - sLocalTick);
    return sLocalBase + (__int64)(elapsed / 1000);
}

/* ---------- отправка ---------- */

static int send_line(const char *line)
{
    if (!net_is_connected()) return 0;
    if (!net_send_line(line)) {
        amity_log("send failed", 0);
        return 0;
    }
    gState.packetsOut++;
    return 1;
}

static void send_hello(void)
{
    char buf[64];
    sprintf(buf, "HELLO|AMITY-VP|%d|%d", AMITY_PROTOCOL_VERSION, AMITY_CLIENT_VERSION);
    send_line(buf);
    amity_log("hello sent", 0);
}

static void send_ping(void)
{
    char buf[64];
    gPingSeq++;
    sprintf(buf, "PING|%ld|%I64d", gPingSeq, utc_now());
    if (send_line(buf)) proto_note_ping_send(gPingSeq);
    gLastPingTick = GetTickCount();
}

static void send_cal_req(void)
{
    char buf[48];
    if (gState.calYear < 1970) return;
    gState.calCount = 0;
    gState.calLoading = 0;
    if (!net_is_connected()) return;
    sprintf(buf, "CAL_REQ|%d|%d", gState.calYear, gState.calMonth);
    if (send_line(buf)) gState.calLoading = 1;
}

/* События выбранного дня страницами.  Хост v102, отвечающий на FEATURE|1,
   шлёт CAL_EVENTS_BEGIN/EVENT/END; старый хост ограничится CAL_DAY и список
   соберётся из месячных маркеров, как раньше. */
static void send_cal_events_req(void)
{
    char buf[64];
    if (!gState.featureOn) return;
    if (!net_is_connected()) return;
    if (gState.calYear < 1970 || gState.calSelectedDay < 1) return;
    gState.calEventsCount = 0;
    gState.calEventsLoading = 0;
    sprintf(buf, "CAL_EVENTS_REQ|%d|%d|%d|%d",
            gState.calYear, gState.calMonth, gState.calSelectedDay,
            gState.calEventsOffset);
    if (send_line(buf)) gState.calEventsLoading = 1;
}

/* Листание страниц событий дня: меняем offset и перезапрашиваем. */
static void cal_events_page(int delta)
{
    int off = gState.calEventsOffset;
    int total = gState.calEventsTotal;

    if (!gState.featureOn) return;
    if (delta < 0) {
        off -= AMITY_MAX_CAL_EVENTS;
        if (off < 0) off = 0;
    } else {
        if (total > 0 && off + AMITY_MAX_CAL_EVENTS >= total)
            return;                     /* за последней страницей пусто */
        off += AMITY_MAX_CAL_EVENTS;
    }
    gState.calEventsOffset = off;
    send_cal_events_req();
}

/* ---------- плеер (хост v102) ---------- */

/* PLAYER уходит только от нажатия пользователя, с текущим generation, чтобы
   хост отбрасывал устаревшие команды.  При переподключении ничего не
   повторяется. */
static void player_cmd(const char *cmd)
{
    char buf[64];
    if (!gState.featureOn) return;               /* старый хост: кнопки молчат */
    if (!gState.trackValid) return;
    if (!gWelcomed || !net_is_connected()) return;
    sprintf(buf, "PLAYER|%lu|%s", gState.trackGen, cmd);
    send_line(buf);
}

static void player_seek(int x)
{
    char buf[64];
    long sec;
    if (!gState.featureOn || !gState.trackValid || !gState.trackSeekable) return;
    if (!gWelcomed || !net_is_connected()) return;
    if (gState.trackLenSec <= 0) return;
    if (x < AMITY_NOW_BAR_X) x = AMITY_NOW_BAR_X;
    if (x > AMITY_NOW_BAR_X + AMITY_NOW_BAR_W) x = AMITY_NOW_BAR_X + AMITY_NOW_BAR_W;
    sec = (long)(x - AMITY_NOW_BAR_X) * gState.trackLenSec / AMITY_NOW_BAR_W;
    sprintf(buf, "PLAYER|%lu|seek|%ld", gState.trackGen, sec);
    send_line(buf);
}

/* ---------- детальные страницы (хост v105) ----------
   Карточка погоды на главной открывает прогноз по часам (WX_DETAIL_REQ ->
   WX_DETAIL_BEGIN/SLOT/END), строка ленты — чтение новости по страницам
   (NEWS_OPEN -> NEWS_TEXT_BEGIN/LINE/END), карточка часов — редактор
   будильника (ALARM_SET -> ALARM_SET_ACK).  Запросы уходят только при
   DETAILS|1 (detailsOn); редактор будильника работает и локально. */

static void send_wx_detail_req(void)
{
    if (!gState.detailsOn) return;
    if (!gWelcomed || !net_is_connected()) return;
    gState.wxDetailLoading = 1;
    gState.wxDetailValid = 0;
    gState.wxDetailReqTick = GetTickCount();
    send_line("WX_DETAIL_REQ");
}

static void send_news_open(int page)
{
    char buf[80];
    if (!gState.detailsOn) return;
    if (!gWelcomed || !net_is_connected()) return;
    if (!gState.newsReaderId[0]) return;
    if (page < 1) page = 1;
    gState.newsReaderPage = page;
    gState.newsReaderLoading = 1;
    gState.newsReaderCount = 0;
    gState.newsReaderReqTick = GetTickCount();
    /* страницы в wire — с нуля (NEWS_TEXT_BEGIN эхом возвращает ту же),
       внутри читателя они с единицы для подписи «1/3» */
    sprintf(buf, "NEWS_OPEN|%s|%d", gState.newsReaderId, page - 1);
    send_line(buf);
}

static void send_alarm_set(void)
{
    char buf[32];
    if (!gWelcomed || !net_is_connected()) {
        /* нет связи: правка остаётся локальной (Pending в amity.ini),
           статус — ошибка; повторная отправка при следующем DETAILS|1 */
        gState.alarmSyncState = 1;
        return;
    }
    if (!gState.detailsOn) {
        /* детальные страницы ещё не согласованы (старый хост или до
           DETAILS|1): escrow жив, повторная отправка при DETAILS|1 */
        gState.alarmSyncState = 1;
        return;
    }
    if (gState.alarmInFlight) {
        /* прошлый ALARM_SET ещё без ACK: не дублируем, правка новее
           ушедшей — alarmResend отправит её после ACK или DETAILS|1 */
        gState.alarmResend = 1;
        return;
    }
    sprintf(buf, "ALARM_SET|%02d%02d|%d",
            gState.alarmHour, gState.alarmMin, gState.alarmEnabled ? 1 : 0);
    if (send_line(buf)) {
        gState.alarmSentHour = gState.alarmHour;
        gState.alarmSentMin = gState.alarmMin;
        gState.alarmSentEnabled = gState.alarmEnabled ? 1 : 0;
        gState.alarmSyncState = 2;
        gState.alarmInFlight = 1;
        gState.alarmResend = 0;
    } else {
        gState.alarmSyncState = 1;
    }
}

/* Открыть чтение новости с указанной строки ленты. */
static void news_open_row(int row)
{
    if (!gState.detailsOn) return;
    if (row < 0 || row >= gState.newsCount) return;
    if (!gState.newsId[row][0]) return;         /* старый хост: id нет */
    gState.newsReaderRow = row;
    /* Заголовок копируется на момент открытия: лента может обновиться
       (NEWS_END), и строка укажет на другую статью или выйдет за список —
       читатель показывает копию, а не текущую строку. */
    setstr(gState.newsReaderTitle, (int)sizeof gState.newsReaderTitle,
           gState.news[row].title);
    setstr(gState.newsReaderId, (int)sizeof gState.newsReaderId,
           gState.newsId[row]);
    gState.newsReaderPages = 0;
    gState.newsReaderKind = 0;
    gState.newsReaderLoading = 0;
    gState.page = AMITY_PAGE_NEWS_READER;
    store_save_page(gState.page);
    send_news_open(1);
}

/* ---------- редактор будильника ---------- */

/* Ввод цифрами: две первые цифры — часы, две следующие — минуты; Enter
   сохраняет.  Клавиатуры на планшете нет, но внешняя USB/на экранной
   клавиатуре цифры практичны. */
static char  sAlarmTyped[5];
static int   sAlarmTypedLen;

static void alarm_edit_open(void)
{
    gState.alarmEditActive = 1;
    gState.alarmEditHour = gState.alarmHour;
    gState.alarmEditMin = gState.alarmMin;
    gState.alarmEditEnabled = gState.alarmEnabled;
    gState.alarmSyncState = -1;
    sAlarmTypedLen = 0;
    gState.page = AMITY_PAGE_ALARM_EDIT;
    store_save_page(gState.page);
}

static void alarm_edit_close(void)
{
    gState.alarmEditActive = 0;
    gState.page = AMITY_PAGE_HOME;
    store_save_page(gState.page);
}

static void alarm_edit_save(void)
{
    /* ввод цифрами не обязан давать валидное время (25:99): клампим,
       чтобы в хост и в amity.ini не ушёл мусор */
    if (gState.alarmEditHour < 0) gState.alarmEditHour = 0;
    if (gState.alarmEditHour > 23) gState.alarmEditHour = 23;
    if (gState.alarmEditMin < 0) gState.alarmEditMin = 0;
    if (gState.alarmEditMin > 59) gState.alarmEditMin = 59;
    gState.alarmEnabled = gState.alarmEditEnabled;
    gState.alarmHour = gState.alarmEditHour;
    gState.alarmMin = gState.alarmEditMin;
    /* escrow ставится до записи: даже если связи нет и ALARM_SET не уйдёт,
       Pending=1 уже в amity.ini, и входящий snapshot не затрёт правку.
       alarmResend поднимается заранее: правка заведомо новее любой летящей
       отправки, и если прошлый ALARM_SET ещё без ACK, свежий уйдёт после
       него (старый ACK не зачистит новую правку). */
    gState.alarmDirty = 1;
    gState.alarmSyncState = 2;
    gState.alarmResend = 1;
    store_save_alarm(&gState, gLastRingDay);
    gState.alarmEditActive = 0;
    gState.page = AMITY_PAGE_HOME;
    store_save_page(gState.page);
    send_alarm_set();
}

static void alarm_edit_digit(int d)
{
    int h, m;
    if (sAlarmTypedLen >= 4) return;
    /* не принимаем цифру, которая даст невалидное время: часы 0-23,
       минуты 0-59 (ввод с клавиатуры без экранной цифровой панели) */
    if (sAlarmTypedLen == 1) {
        h = (sAlarmTyped[0] - '0') * 10 + d;
        if (h > 23) return;
    } else if (sAlarmTypedLen == 2) {
        if (d > 5) return;                   /* первая цифра минут: 0-5 */
    } else if (sAlarmTypedLen == 3) {
        m = (sAlarmTyped[2] - '0') * 10 + d;
        if (m > 59) return;
    }
    sAlarmTyped[sAlarmTypedLen++] = (char)('0' + d);
    sAlarmTyped[sAlarmTypedLen] = 0;
    if (sAlarmTypedLen == 2)
        gState.alarmEditHour = (sAlarmTyped[0] - '0') * 10 + (sAlarmTyped[1] - '0');
    else if (sAlarmTypedLen == 4)
        gState.alarmEditMin = (sAlarmTyped[2] - '0') * 10 + (sAlarmTyped[3] - '0');
}

/* ---------- заметки: отправка ---------- */

/* Кусок снимка в hex (160 байт = 320 цифр). */
static void notes_send_chunk(void)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *bits = notes_snapshot_bits();
    char buf[AMITY_NET_LINE_MAX];
    int i, p, base;

    base = gNoteChunk * NOTE_CHUNK_BYTES;
    p = sprintf(buf, "NOTE_DATA|%d|%d|", gNoteId, gNoteChunk);
    for (i = 0; i < NOTE_CHUNK_BYTES; i++) {
        unsigned char b = bits[base + i];
        buf[p++] = hex[b >> 4];
        buf[p++] = hex[b & 15];
    }
    buf[p] = 0;
    send_line(buf);
}

/* Нажатие «Отправить»: снимок холста фиксируется здесь и больше не меняется,
   даже если пользователь продолжает рисовать.  Очередь ограничена 50 кусками
   и не возобновляется после обрыва. */
static void notes_begin_send(void)
{
    char buf[64];

    if (gNoteSending) return;                    /* «занято» не трогает снимок */
    if (!gState.featureOn || !gWelcomed || !net_is_connected()) {
        gState.noteResult = 1;
        setstr(gState.noteResultText, (int)sizeof gState.noteResultText, TXT_OFFLINE);
        return;
    }
    gNoteId++;
    if (gNoteId < 1) gNoteId = 1;
    gNoteChunk = 0;
    notes_snapshot_copy();
    sprintf(buf, "NOTE_BEGIN|%d", gNoteId);
    if (!send_line(buf)) {
        gState.noteResult = 1;
        setstr(gState.noteResultText, (int)sizeof gState.noteResultText, TXT_OFFLINE);
        return;
    }
    gNoteSending = 1;
    gState.noteSending = 1;
    gState.noteResult = -1;
}

/* ---------- связь ---------- */

static void on_connected(void)
{
    gWelcomed = 0;
    gPingSeq = 0;
    gLastPingTick = GetTickCount();
    net_clear_error();
    gState.latencyMs = -1;      /* первый PONG ещё не приходил */
    proto_reset_ping();         /* PONG со старой сессии своим не сочтём */
    /* Новая сессия: детальные страницы согласуются заново (хост сам
       объявит DETAILS|1).  Escrow будильника живёт до ALARM_SET_ACK|ok:
       правка не затирается свежим snapshot и повторно уходит хосту, как
       только DETAILS|1 подтвердит детальные страницы.  Летящий ALARM_SET
       старой сессии устарел: флаги полёта сбрасываются, alarmDirty остаётся. */
    gState.detailsOn = 0;
    gState.alarmSyncState = -1;
    gState.alarmInFlight = 0;
    gState.alarmResend = 0;
    send_hello();
}

static void on_welcome(void)
{
    gWelcomed = 1;
    gLastPingTick = GetTickCount();
    net_clear_error();
    gState.lastError[0] = 0;
    amity_log("welcome", 0);
    /* Согласование расширений v102: хост, знающий WX/NEWS/PLAYBACK/NOTE/
       CAL_EVENTS, ответит FEATURE|1; старый хост просто не знает команды.
       v105: хост сам объявляет DETAILS|1, клиентской строки не требуется. */
    send_line("FEATURE|1");
    if (gState.page == AMITY_PAGE_CALENDAR) send_cal_req();
}

/* ---------- будильник ---------- */

static void ring_alarm(long today)
{
    char buf[64];
    gState.alarmRinging = 1;
    gLastRingDay = today;
    store_save_alarm(&gState, gLastRingDay);
    alarm_sound_start();                 /* звук: синтезированный WAV, петля */
    sprintf(buf, "ALARM_ACK|%I64d", utc_now());
    send_line(buf);
    amity_log("alarm ringing", 0);
}

static void check_alarm(void)
{
    int Y, M, D, hh, mi, ss;
    long today, start;

    if (gState.alarmRinging) return;
    amity_split_seconds(gState.localSeconds, &Y, &M, &D, &hh, &mi, &ss);
    today = amity_days_from_civil(Y, M, D);

    if (gSnoozeUntil > 0 && gState.localSeconds >= gSnoozeUntil) {
        gSnoozeUntil = 0;
        ring_alarm(today);
        return;
    }
    if (!gState.alarmEnabled) return;
    if (gState.alarmDateY >= 1970 && gState.alarmDateM >= 1 && gState.alarmDateD >= 1) {
        start = amity_days_from_civil(gState.alarmDateY, gState.alarmDateM,
                                      gState.alarmDateD);
        if (today < start) return;
    }
    if (hh != gState.alarmHour || mi != gState.alarmMin) return;
    if (today == gLastRingDay) return;      /* за те же сутки второй раз не звеним */
    ring_alarm(today);
}

/* ---------- действия экрана ---------- */

static void macro_press(int i)
{
    char buf[64];
    if (i < 0 || i >= gState.macroCount) return;
    if (!gWelcomed || !net_is_connected()) {
        setstr(gState.lastError, (int)sizeof gState.lastError, TXT_OFFLINE);
        amity_log("macro ignored: offline", gState.macros[i].id);
        return;
    }
    /* MACRO уходит ровно один раз: повторов при переподключении нет,
       в очередь действие не ставится. */
    sprintf(buf, "MACRO|%d", gState.macros[i].id);
    if (send_line(buf)) {
        gState.macroResult = -1;
        gState.macroResultId = gState.macros[i].id;
        amity_log("macro sent", gState.macros[i].id);
    } else {
        setstr(gState.lastError, (int)sizeof gState.lastError, TXT_OFFLINE);
    }
}

static void cal_shift(int delta)
{
    int m = gState.calMonth + delta;
    int y = gState.calYear;

    if (y < 1970) return;
    if (m < 1) { m = 12; y--; }
    if (m > 12) { m = 1; y++; }
    gState.calYear = y;
    gState.calMonth = m;
    gState.calSelectedDay = 1;
    gState.calEventsOffset = 0;
    send_cal_req();
    send_cal_events_req();
}

static void cal_enter(void)
{
    int Y, M, D, hh, mi, ss;

    if (gState.calYear < 1970) {
        amity_split_seconds(gState.localSeconds, &Y, &M, &D, &hh, &mi, &ss);
        gState.calYear = Y;
        gState.calMonth = M;
        gState.calSelectedDay = D;
    }
    gState.calEventsOffset = 0;
    send_cal_req();
    send_cal_events_req();
}

/* ---------- автозагрузка (страница «Система») ----------
   Значение в HKCU\...\Run.  Реестр читается только при входе на страницу
   и при нажатии тумблера; сборки и тесты реестр не трогают. */

#define RUN_KEY    "Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE  "AmityLink"

/* Путь для автозагрузки в кавычках.  Если клиент запущен под старым именем
   CLIENTA/CLIENTB.EXE, а рядом лежит лаунчер AMITY.EXE — в автозагрузку
   пишем лаунчер.  Иначе — текущий модуль. */
static void autostart_path(char *out, int cap)
{
    char mod[MAX_PATH], sib[MAX_PATH], *slash, *base;
    DWORD attr, n;

    if (!out || cap <= 0) return;
    out[0] = 0;
    n = GetModuleFileNameA(NULL, mod, (DWORD)sizeof mod);
    /* Win95 при обрезке может оставить буфер без завершающего NUL */
    if (n == 0 || n >= (DWORD)sizeof mod) return;
    mod[n] = 0;
    if (!mod[0]) return;

    slash = strrchr(mod, '\\');
    if (!slash) slash = strrchr(mod, '/');
    base = slash ? slash + 1 : mod;

    if (_stricmp(base, "clienta.exe") == 0 || _stricmp(base, "clientb.exe") == 0) {
        size_t dirlen = slash ? (size_t)(slash - mod + 1) : 0;
        if (dirlen + sizeof "AMITY.EXE" <= sizeof sib) {
            memcpy(sib, mod, dirlen);
            sib[dirlen] = 0;
            strcat(sib, "AMITY.EXE");
            attr = GetFileAttributesA(sib);
            if (attr != 0xFFFFFFFF && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                memcpy(mod, sib, strlen(sib) + 1);
            }
        }
    }

    if ((int)strlen(mod) + 3 > cap) return;
    out[0] = '"';
    memcpy(out + 1, mod, strlen(mod) + 1);
    strcat(out, "\"");
}

static int autostart_get(void)
{
    HKEY key;
    char buf[64];
    DWORD size = sizeof buf;
    LONG r;

    r = RegOpenKeyExA(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_QUERY_VALUE, &key);
    if (r != ERROR_SUCCESS) return 0;
    r = RegQueryValueExA(key, RUN_VALUE, NULL, NULL, (LPBYTE)buf, &size);
    RegCloseKey(key);
    return (r == ERROR_SUCCESS && size > 0) ? 1 : 0;
}

static void autostart_refresh(void)
{
    gState.autostartOn = autostart_get();
}

/* Тумблер: значения нет — пишем свой путь в кавычках; есть — удаляем
   только своё значение. */
static void autostart_toggle(void)
{
    HKEY key;
    LONG r;
    char path[2 * MAX_PATH + 2];

    r = RegCreateKeyExA(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0,
                        KEY_SET_VALUE | KEY_QUERY_VALUE, NULL, &key, NULL);
    if (r != ERROR_SUCCESS) {
        amity_log("autostart open failed", (int)r);
        return;
    }
    if (autostart_get()) {
        r = RegDeleteValueA(key, RUN_VALUE);
        if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND)
            amity_log("autostart delete failed", (int)r);
    } else {
        autostart_path(path, (int)sizeof path);
        if (path[0]) {
            r = RegSetValueExA(key, RUN_VALUE, 0, REG_SZ,
                              (const BYTE *)path, (DWORD)strlen(path) + 1);
            if (r != ERROR_SUCCESS)
                amity_log("autostart set failed", (int)r);
        }
    }
    RegCloseKey(key);
    autostart_refresh();
}

/* ---------- передача файлов и обновлений (хост v103) ----------
   Командный протокол — docs/file-transfer.md; сами данные гоняет ядро
   file_transfer.cpp (один сеанс за раз, работает из ft_tick таймера).
   Здесь: каталоги, зеркало состояния на экран и переходы
   «предложение -> сеанс -> итог». */

static void ft_cleanup_offer(void)
{
    gState.offerKind = AMITY_OFFER_KIND_FILE;
    gState.offerToken[0] = 0;
    gState.offerName[0] = 0;
    gState.offerSize = 0;
    gState.offerSha[0] = 0;
}

static void ft_cleanup_put(void)
{
    gState.putPending = 0;
    gState.putId = 0;
    gState.putPath[0] = 0;
    gState.putName[0] = 0;
    gState.putSize = 0;
    gState.putSha[0] = 0;
    gState.putToken[0] = 0;
    gState.putRejectToken[0] = 0;
    gState.putResult = -1;
    gState.putDone = 0;
    gState.putResultText[0] = 0;
}

/* Синхронный сбой старта сеанса: ядро осталось в IDLE, но экран должен
   держать ошибку.  gPrevFt=ERROR не даёт ft_pump повторить переход в ERROR
   (и дублировать FILE_RESULT|error), а gFtFail заставляет ft_pump
   показывать ERROR, пока пользователь не уберёт его. */
static void ft_fail(const char *text)
{
    gFtFail = 1;
    gPrevFt = AMITY_FT_STATE_ERROR;
    setstr(gState.ftError, (int)sizeof gState.ftError, text);
    gState.ftState = AMITY_FT_UI_ERROR;
    gState.ftBusy = 0;
    gState.ftDone = 0;
    gState.ftTotal = 0;
}

/* Каталог EXE и <каталог>\INBOX.  Загрузчик работает в каталоге клиента,
   поэтому UPDATE.PKG и запросы INSTALL/ROLLBACK пишутся туда же. */
static void ft_dirs(void)
{
    char mod[MAX_PATH], *slash;
    DWORD n = GetModuleFileNameA(NULL, mod, (DWORD)sizeof mod);

    if (n == 0 || n >= (DWORD)sizeof mod) mod[0] = 0;
    else mod[n] = 0;
    slash = strrchr(mod, '\\');
    if (slash) *slash = 0;
    else mod[0] = 0;
    setstr(gAppDir, (int)sizeof gAppDir, mod);
    if (gAppDir[0]) sprintf(gInboxDir, "%s\\INBOX", gAppDir);
    else setstr(gInboxDir, (int)sizeof gInboxDir, "INBOX");
}

static void ft_ensure_inbox(void)
{
    if (!gInboxDir[0]) return;
    CreateDirectoryA(gInboxDir, NULL);     /* уже есть — ошибка не важна */
}

static unsigned long ft_read_le32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

/* Быстрая проверка заголовка .AMU (launcher/README.md); подпись и SHA-256
   тела при установке проверяет загрузчик. */
static int ft_pkg_version(void)
{
    char path[MAX_PATH];
    HANDLE h;
    DWORD got = 0, size;
    unsigned char hdr[24];
    unsigned long v;

    if (!gAppDir[0]) return 0;
    sprintf(path, "%s\\UPDATE.PKG", gAppDir);
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    size = GetFileSize(h, NULL);
    ReadFile(h, hdr, sizeof hdr, &got, NULL);
    CloseHandle(h);
    if (got != sizeof hdr || size <= 120 || size > AMITY_FT_MAX_SIZE ||
        memcmp(hdr, "AMITYUP\0", 8) != 0 || ft_read_le32(hdr + 8) != 1 ||
        ft_read_le32(hdr + 16) != size - 120 || ft_read_le32(hdr + 20) != 1)
        return 0;
    v = ft_read_le32(hdr + 12);
    if (v == 0 || v > 0x7fffffffUL) return 0;
    return (int)v;
}

/* Последний компонент пути (для FILE_SEND). */
static void ft_basename(const char *path, char *out, int cap)
{
    const char *bs = strrchr(path, '\\');
    const char *fs = strrchr(path, '/');
    const char *base = path;

    if (bs && bs + 1 > base) base = bs + 1;
    if (fs && fs + 1 > base) base = fs + 1;
    setstr(out, cap, base);
}

/* Путь к соседнему загрузчику AMITY.EXE, если клиент запущен как
   CLIENTA/CLIENTB.EXE (тот же шаблон, что у автозагрузки). */
static void ft_launcher_path(char *out, int cap)
{
    char mod[MAX_PATH], sib[MAX_PATH], *slash, *base;
    DWORD attr, n;

    if (!out || cap <= 0) return;
    out[0] = 0;
    n = GetModuleFileNameA(NULL, mod, (DWORD)sizeof mod);
    if (n == 0 || n >= (DWORD)sizeof mod) return;
    mod[n] = 0;
    slash = strrchr(mod, '\\');
    if (!slash) slash = strrchr(mod, '/');
    base = slash ? slash + 1 : mod;
    if (_stricmp(base, "clienta.exe") == 0 || _stricmp(base, "clientb.exe") == 0) {
        size_t dirlen = slash ? (size_t)(slash - mod + 1) : 0;
        if (dirlen + sizeof "AMITY.EXE" <= sizeof sib) {
            memcpy(sib, mod, dirlen);
            sib[dirlen] = 0;
            strcat(sib, "AMITY.EXE");
            attr = GetFileAttributesA(sib);
            if (attr != 0xFFFFFFFF && !(attr & FILE_ATTRIBUTE_DIRECTORY))
                setstr(out, cap, sib);
        }
    }
}

/* Откат доступен, когда клиент запущен загрузчиком (переменную
   AMITY_READY_EVENT задаёт только он) или рядом лежит AMITY.EXE. */
static void ft_upd_rollback(void)
{
    char env[64], path[MAX_PATH];
    DWORD len = GetEnvironmentVariableA("AMITY_READY_EVENT", env, (DWORD)sizeof env);

    if (len > 0 && len < (DWORD)sizeof env) { gState.updRollback = 1; return; }
    ft_launcher_path(path, (int)sizeof path);
    gState.updRollback = path[0] ? 1 : 0;
}

/* Ответ хосту по управляющему каналу для GET: подтверждаем приём.
   Формат — ровно 4 поля, текст пуст: FILE_RESULT|<token>|ok| */
static void ft_send_get_ok(void)
{
    char buf[80];
    if (!gState.offerToken[0]) return;
    sprintf(buf, "FILE_RESULT|%s|ok|", gState.offerToken);
    send_line(buf);
}

/* Начать приём входящего предложения.  Кнопки доступны только когда ядро
   свободно; новая попытка продолжается с проверенного .PAR места. */
static void ft_start_download(void)
{
    AmityFtMeta m;
    char err[96];

    if (!gState.offerToken[0]) return;
    if (!net_is_connected()) {
        ft_fail(TXT_OFFLINE);
        return;
    }
    memset(&m, 0, sizeof m);
    m.kind = gState.offerKind;
    m.size = gState.offerSize;
    setstr(m.sha256, (int)sizeof m.sha256, gState.offerSha);
    setstr(m.name, (int)sizeof m.name, gState.offerName);
    setstr(m.token, (int)sizeof m.token, gState.offerToken);
    if (gState.offerKind == AMITY_OFFER_KIND_UPDATE) {
        setstr(m.destDir, (int)sizeof m.destDir, gAppDir);
        setstr(m.finalName, (int)sizeof m.finalName, "UPDATE.PKG");
    } else {
        setstr(m.destDir, (int)sizeof m.destDir, gInboxDir);
        m.finalName[0] = 0;
    }
    gState.ftDone = 0;
    gState.ftTotal = 0;
    gState.updReady = 0;
    gState.updVersion = 0;
    ft_cleanup_put();                 /* один сеанс: прежняя отправка забыта */
    gFtFail = 0;
    gFtDismiss = 0;
    if (!ft_start_get(&m, net_host_addr(), net_peer_port(),
                      err, sizeof err)) {
        /* сбой старта показан на экране; предложение остаётся, чтобы хост
           держал токен, а Retry продолжил с того же смещения */
        ft_fail(err);
        amity_log("get start failed", 0);
    }
}

/* Отказаться от входящего предложения: хосту уходит FILE_RESULT|declined,
   карточка снимается; проверенный .PAR остаётся до повторного предложения. */
static void ft_decline_offer(void)
{
    char buf[80];
    if (gState.offerToken[0]) {
        sprintf(buf, "FILE_RESULT|%s|declined|", gState.offerToken);
        send_line(buf);
        amity_log("offer declined", 0);
    }
    ft_cleanup_offer();
    gState.ftError[0] = 0;
    gFtFail = 0;
    gFtDismiss = 1;
}

/* Прервать текущий сеанс: ядро закрывает сокет и хранит .PAR, предложение
   остаётся — приём можно продолжить позже (кнопки снова на экране). */
static void ft_cancel_session(void)
{
    ft_cancel();
    ft_cleanup_put();                  /* ожидание токена отправки снято */
    gState.ftError[0] = 0;
    gFtFail = 0;
    gFtDismiss = 1;
}

/* Предложить файл хосту.  Размер и SHA-256 считаются синхронно один раз
   (не больше 16 МиБ); дальше ждём FILE_UPLOAD или ранний FILE_RESULT. */
static void ft_send_file(const char *path)
{
    char sha[65], buf[AMITY_NET_LINE_MAX];
    unsigned long len = 0;
    int id;

    gFtFail = 0;
    gFtDismiss = 0;
    if (!gWelcomed || !net_is_connected()) {
        ft_fail(TXT_OFFLINE);
        return;
    }
    if (!amity_sha256_file(path, sha, &len)) {
        ft_fail(TXT_OPEN_ERR);
        return;
    }
    if (len > AMITY_FT_MAX_SIZE) {
        ft_fail(TXT_TOOBIG);
        return;
    }
    gPutSeq++;
    if (gPutSeq < 1) gPutSeq = 1;
    id = gPutSeq;
    setstr(gState.putPath, (int)sizeof gState.putPath, path);
    ft_basename(path, gState.putName, (int)sizeof gState.putName);
    if (!gState.putName[0]) {
        ft_fail(TXT_BADNAME);
        return;
    }
    gState.putId = id;
    gState.putSize = len;
    setstr(gState.putSha, (int)sizeof gState.putSha, sha);
    gState.putToken[0] = 0;
    gState.putRejectToken[0] = 0;
    gState.putResult = -1;
    gState.putDone = 0;
    gState.putResultText[0] = 0;
    gState.ftDone = 0;
    gState.ftTotal = 0;
    gState.updReady = 0;
    gState.updVersion = 0;
    sprintf(buf, "FILE_SEND|%d|%lu|%s|%s", id, len, sha, gState.putName);
    if (!send_line(buf)) {
        ft_fail(TXT_OFFLINE);
        return;
    }
    gState.putPending = 1;
    gState.ftState = AMITY_FT_UI_IDLE;
    amity_log("file send", id);
}

/* FILE_UPLOAD получен: запустить отправку по токену хоста. */
static void ft_start_put(void)
{
    AmityFtMeta m;
    char err[96];

    if (!gState.putToken[0] || !gState.putPath[0]) return;
    memset(&m, 0, sizeof m);
    m.kind = AMITY_FT_KIND_FILE;
    m.size = gState.putSize;
    setstr(m.sha256, (int)sizeof m.sha256, gState.putSha);
    setstr(m.name, (int)sizeof m.name, gState.putName);
    setstr(m.token, (int)sizeof m.token, gState.putToken);
    setstr(m.destDir, (int)sizeof m.destDir, gInboxDir);
    m.finalName[0] = 0;
    gState.putPending = 0;
    gState.updReady = 0;
    gState.updVersion = 0;
    gFtFail = 0;
    gFtDismiss = 0;
    if (!ft_start_put(&m, gState.putPath, net_host_addr(), net_peer_port(),
                      err, sizeof err)) {
        ft_fail(err);
        amity_log("put start failed", 0);
    }
}

/* Диалог выбора файла для отправки (GetOpenFileNameA). */
static void ft_upload_choose(void)
{
    OPENFILENAMEA ofn;
    char file[MAX_PATH];

    if (!gState.filesOn) return;
    file[0] = 0;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = gWnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)sizeof file;
    /* «Все файлы (*.*)» в CP1251 */
    ofn.lpstrFilter = "\xC2\xF1\xE5 \xF4\xE0\xE9\xEB\xFB (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (GetOpenFileNameA(&ofn)) ft_send_file(file);
}

/* Повтор после ошибки: GET продолжается с проверенного места, PUT пробует
   новую отправку FILE_SEND с тем же файлом. */
static void ft_retry(void)
{
    if (gState.offerToken[0]) ft_start_download();
    else if (gState.putPath[0]) ft_send_file(gState.putPath);
}

/* «Установить»: сохранить локальное состояние, написать INSTALL.REQ и
   запустить загрузчик (немедленное применение).  UPDATE.PKG уже проверен
   ядром (длина/SHA-256) до публикации в DONE, INSTALL.REQ/UPDATE.PKG клиент
   никогда не удаляет. */
static void ft_install(void)
{
    char path[MAX_PATH];
    HANDLE h;

    notes_save();
    store_save_alarm(&gState, gLastRingDay);
    store_save_page(gState.page);

    if (gAppDir[0]) sprintf(path, "%s\\INSTALL.REQ", gAppDir);
    else setstr(path, (int)sizeof path, "INSTALL.REQ");
    h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        amity_log("install req failed", (int)GetLastError());
        return;                     /* не уходим: кнопку можно нажать снова */
    }
    CloseHandle(h);

    ft_launcher_path(path, (int)sizeof path);
    if (path[0]) {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessA(path, NULL, NULL, NULL, FALSE,
                           CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else {
            amity_log("launcher start failed", (int)GetLastError());
        }
    }
    DestroyWindow(gWnd);
}

/* «Откат»: пустой ROLLBACK.REQ и корректное закрытие — загрузчик
   переключит слот при следующем запуске (launcher/README.md). */
static void ft_rollback(void)
{
    char path[MAX_PATH];
    HANDLE h;

    notes_save();
    store_save_alarm(&gState, gLastRingDay);
    store_save_page(gState.page);

    if (gAppDir[0]) sprintf(path, "%s\\ROLLBACK.REQ", gAppDir);
    else setstr(path, (int)sizeof path, "ROLLBACK.REQ");
    h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        amity_log("rollback req failed", (int)GetLastError());
        return;
    }
    CloseHandle(h);
    amity_log("rollback requested", 0);
    DestroyWindow(gWnd);
}

/* Шаг ядра передачи и зеркало состояния на экран.  Каждый тик, после
   разбора строк — чтобы только что полученный FILE_UPLOAD успел начать
   отправку.  Переходы DONE/ERROR дают ответ хосту (для GET) и заполняют
   карточку результата. */
static void ft_pump(void)
{
    int st;

    ft_tick();
    st = ft_state();
    gState.ftBusy = ft_is_busy();
    gState.ftDone = ft_bytes_done();
    gState.ftTotal = ft_bytes_total();
    setstr(gState.ftStatus, (int)sizeof gState.ftStatus, ft_status_text());

    if (st == AMITY_FT_STATE_DONE && gPrevFt != AMITY_FT_STATE_DONE) {
        gFtDismiss = 0;
        setstr(gState.ftResultPath, (int)sizeof gState.ftResultPath,
               ft_result_path());
        if (gState.offerToken[0] && !gState.putToken[0]) {
            /* GET завершён: подтверждаем хосту; для обновления читаем версию */
            if (gState.offerKind == AMITY_OFFER_KIND_UPDATE) {
                gState.updVersion = ft_pkg_version();
                gState.updReady = (gState.updVersion > 0);
            }
            ft_send_get_ok();
            /* Предложение исполнено: токен гасим, иначе карточка «Принять/
               Отклонить» снова перекрывает результат (для обновления —
               «Установить», для обычного файла — «Сохранён в INBOX»).  Имя
               и вид остаются для карточки результата; новое FILE_OFFER
               просто перезапишет их. */
            gState.offerToken[0] = 0;
            if (gState.offerKind == AMITY_OFFER_KIND_UPDATE && !gState.updReady)
                ft_fail("");
            amity_log("get done", 0);
        } else {
            amity_log("put done", 0);   /* итог придёт FILE_RESULT от хоста */
        }
    }
    if (st == AMITY_FT_STATE_ERROR && gPrevFt != AMITY_FT_STATE_ERROR) {
        /* ошибку показываем на экране, но хосту не отчитываемся: предложение
           и токен остаются, Retry продолжит с проверенного смещения */
        gFtDismiss = 0;
        setstr(gState.ftError, (int)sizeof gState.ftError, ft_result_error());
        gState.ftDone = 0;
        gState.ftTotal = 0;
        if (gState.offerToken[0] && !gState.putToken[0])
            amity_log("get error", 0);
        else
            amity_log("put error", 0);
    }
    gPrevFt = st;

    /* снятая пользователем ошибка: экран молчит, ядро держит ERROR до
       следующего ft_start_*; синхронный сбой старта (gFtFail) показываем,
       пока пользователь его не уберёт */
    if (gFtDismiss &&
        (st == AMITY_FT_STATE_ERROR ||
         (st == AMITY_FT_STATE_DONE && gState.offerKind == AMITY_OFFER_KIND_UPDATE &&
          !gState.updReady)))
        st = AMITY_FT_STATE_IDLE;
    if (gFtFail) st = AMITY_FT_STATE_ERROR;
    gState.ftState = st;
}

static void handle_action(int act, int x, int y)
{
    if (act >= AMITY_ACT_CAL_DAY_FIRST && act < AMITY_ACT_CAL_DAY_FIRST + 42) {
        int idx = act - AMITY_ACT_CAL_DAY_FIRST;
        int first = weekday_mon(gState.calYear, gState.calMonth, 1);
        int dim = days_in_month(gState.calYear, gState.calMonth);
        int day = idx - first + 1;
        if (day >= 1 && day <= dim) {
            gState.calSelectedDay = day;
            gState.calEventsOffset = 0;      /* события дня листаем с нуля */
            send_cal_events_req();
        }
        return;
    }
    if (act >= AMITY_ACT_MACRO_FIRST && act < AMITY_ACT_MACRO_FIRST + AMITY_MAX_MACROS) {
        macro_press(act - AMITY_ACT_MACRO_FIRST);
        return;
    }
    if (act >= AMITY_ACT_NEWS_OPEN_FIRST && act < AMITY_ACT_NEWS_OPEN_FIRST + AMITY_MAX_NEWS) {
        news_open_row(act - AMITY_ACT_NEWS_OPEN_FIRST);
        return;
    }
    if (act >= AMITY_ACT_NAV_FIRST && act < AMITY_ACT_NAV_FIRST + 4) {
        int page = act - AMITY_ACT_NAV_FIRST;
        gState.page = page;
        store_save_page(page);
        if (page == AMITY_PAGE_CALENDAR) cal_enter();
        if (page == AMITY_PAGE_SYSTEM) autostart_refresh();
        return;
    }
    switch (act) {
    case AMITY_ACT_ALARM_STOP:
        gState.alarmRinging = 0;
        gSnoozeUntil = 0;
        alarm_sound_stop();
        store_save_alarm(&gState, gLastRingDay);
        amity_log("alarm stop", 0);
        break;
    case AMITY_ACT_ALARM_SNOOZE:
        gState.alarmRinging = 0;
        gSnoozeUntil = gState.localSeconds + SNOOZE_SEC;
        alarm_sound_stop();
        amity_log("alarm snooze", 0);
        break;
    case AMITY_ACT_CAL_PREV:
        cal_shift(-1);
        break;
    case AMITY_ACT_CAL_NEXT:
        cal_shift(1);
        break;
    case AMITY_ACT_PING:
        send_ping();
        break;
    case AMITY_ACT_AUTOSTART:
        autostart_toggle();
        break;
    case AMITY_ACT_LANG_TOGGLE:
        gState.lang = gState.lang ? 0 : 1;
        store_save_ui(gState.lang, gState.theme);
        break;
    case AMITY_ACT_THEME_TOGGLE:
        gState.theme = gState.theme ? 0 : 1;
        store_save_ui(gState.lang, gState.theme);
        break;
    case AMITY_ACT_FILES:
        if (gState.page != AMITY_PAGE_FILES) {
            gFilesBackPage = gState.page;
            gState.page = AMITY_PAGE_FILES;
            store_save_page(gState.page);
        }
        break;
    case AMITY_ACT_FILES_BACK:
        gState.page = gFilesBackPage;
        store_save_page(gState.page);
        break;
    case AMITY_ACT_FILES_ACCEPT:
        ft_start_download();
        break;
    case AMITY_ACT_FILES_DECLINE:
        ft_decline_offer();
        break;
    case AMITY_ACT_FILES_CANCEL:
        ft_cancel_session();
        break;
    case AMITY_ACT_FILES_RETRY:
        ft_retry();
        break;
    case AMITY_ACT_FILES_UPLOAD:
        ft_upload_choose();
        break;
    case AMITY_ACT_FILES_INSTALL:
        ft_install();
        break;
    case AMITY_ACT_FILES_ROLLBACK:
        ft_rollback();
        break;
    /* детальные страницы (хост v105) */
    case AMITY_ACT_WX_DETAIL:
        if (gState.detailsOn) {
            gState.page = AMITY_PAGE_WX_DETAIL;
            store_save_page(gState.page);
            send_wx_detail_req();
        }
        break;
    case AMITY_ACT_WX_DETAIL_BACK:
        gState.page = AMITY_PAGE_HOME;
        store_save_page(gState.page);
        break;
    case AMITY_ACT_NEWS_READER_BACK:
        gState.page = AMITY_PAGE_NEWS;
        store_save_page(gState.page);
        break;
    case AMITY_ACT_NEWS_READER_PREV:
        if (gState.newsReaderPages > 0 && gState.newsReaderPage > 1)
            send_news_open(gState.newsReaderPage - 1);
        break;
    case AMITY_ACT_NEWS_READER_NEXT:
        if (gState.newsReaderPages > 0 && gState.newsReaderPage < gState.newsReaderPages)
            send_news_open(gState.newsReaderPage + 1);
        break;
    case AMITY_ACT_ALARM_EDIT:
        alarm_edit_open();
        break;
    case AMITY_ACT_ALARM_EDIT_BACK:
        alarm_edit_close();
        break;
    case AMITY_ACT_ALARM_EDIT_SAVE:
        alarm_edit_save();
        break;
    case AMITY_ACT_ALARM_EDIT_HPLUS:
        sAlarmTypedLen = 0;
        if (++gState.alarmEditHour > 23) gState.alarmEditHour = 0;
        break;
    case AMITY_ACT_ALARM_EDIT_HMINUS:
        sAlarmTypedLen = 0;
        if (--gState.alarmEditHour < 0) gState.alarmEditHour = 23;
        break;
    case AMITY_ACT_ALARM_EDIT_MPLUS:
        sAlarmTypedLen = 0;
        if (++gState.alarmEditMin > 59) gState.alarmEditMin = 0;
        break;
    case AMITY_ACT_ALARM_EDIT_MMINUS:
        sAlarmTypedLen = 0;
        if (--gState.alarmEditMin < 0) gState.alarmEditMin = 59;
        break;
    case AMITY_ACT_ALARM_EDIT_TOGGLE:
        sAlarmTypedLen = 0;
        gState.alarmEditEnabled = gState.alarmEditEnabled ? 0 : 1;
        break;
    case AMITY_ACT_NOTES:
        gState.page = AMITY_PAGE_NOTES;
        store_save_page(gState.page);
        break;
    case AMITY_ACT_NOTE_BACK:
        gState.page = AMITY_PAGE_HOME;
        store_save_page(gState.page);
        break;
    case AMITY_ACT_NOTE_CLEAR:
        notes_clear();
        notes_save();
        gState.noteResult = -1;
        gState.noteSavedTick = GetTickCount();
        break;
    case AMITY_ACT_NOTE_SEND:
        notes_begin_send();
        break;
    case AMITY_ACT_NOW_PREV:
        player_cmd("prev");
        break;
    case AMITY_ACT_NOW_TOGGLE:
        player_cmd("toggle");
        break;
    case AMITY_ACT_NOW_NEXT:
        player_cmd("next");
        break;
    case AMITY_ACT_NOW_SEEK:
        player_seek(x);
        break;
    case AMITY_ACT_CAL_EV_PREV:
        cal_events_page(-1);
        break;
    case AMITY_ACT_CAL_EV_NEXT:
        cal_events_page(1);
        break;
    default:
        break;
    }
}

/* ---------- шаг таймера ---------- */

static int app_tick(void)
{
    DWORD now = GetTickCount();
    char buf[AMITY_NET_LINE_MAX];
    int flags, st, dirty = 0;

    net_poll();

    if (gWelcomed && !net_is_connected()) {
        gWelcomed = 0;
        /* оборванные запросы детальных страниц больше не ждём: загрузка
           снимется, чтобы экран не висел на «Загрузка…» после разрыва */
        gState.wxDetailLoading = 0;
        gState.newsReaderLoading = 0;
        amity_log("link lost", 0);
    }
    if (net_take_connected()) on_connected();

    while (net_read_line(buf, (int)sizeof buf)) {
        int rc;
        dirty = 1;                      /* строка дошла: экран мог измениться */
        rc = proto_handle_line(&gState, buf);

        gState.packetsIn++;

        if (rc == AMITY_LINE_UNKNOWN || rc == AMITY_LINE_BAD ||
            rc == AMITY_LINE_FIELD_LONG) {
            amity_log("line rejected", -rc);
            setstr(gState.lastError, (int)sizeof gState.lastError, TXT_BADLINE);
        }
        flags = proto_take_flags();
        if (flags & AMITY_PF_SAVE_ALARM) store_save_alarm(&gState, gLastRingDay);
        if (flags & AMITY_PF_WELCOME) on_welcome();
        if (flags & AMITY_PF_FEATURE) {
            /* расширения согласованы: если календарь уже открыт, запросить
               события выбранного дня */
            amity_log("features on", 0);
            if (gState.page == AMITY_PAGE_CALENDAR) send_cal_events_req();
        }
        if (flags & AMITY_PF_FILES) {
            amity_log("files on", 0);
        }
        if (flags & AMITY_PF_DETAILS) {
            /* детальные страницы согласованы (хост v105): если escrow
               будильника жив (сохранили без связи или ACK не пришёл),
               отправляем ALARM_SET снова — идемпотентно, те же значения */
            amity_log("details on", 0);
            if (gState.alarmDirty) send_alarm_set();
        }
        if (flags & AMITY_PF_WX_DETAIL) {
            /* прогноз по часам обновился; кадр перерисуется по dirty выше */
        }
        if (flags & AMITY_PF_NEWS_TEXT) {
            /* текст новости обновился; читатель перерисуется по dirty */
        }
        if (flags & AMITY_PF_ALARM_ACK) {
            /* итог ALARM_SET: escrow мог быть снят парсером; зафиксируем
               в amity.ini.  Если ACK закрыл только старую отправку, а правка
               уже новее (alarmResend) — шлём текущие значения сразу. */
            store_save_alarm(&gState, gLastRingDay);
            if (gState.alarmDirty && gState.alarmResend) send_alarm_set();
        }
        if (flags & AMITY_PF_FT_UPLOAD) {
            /* ПК разрешил отправку: начинаем сеанс PUT */
            ft_start_put();
        }
        if (flags & AMITY_PF_FT_RESULT) {
            /* итог отправки известен: ожидание снимается, экран обновляется */
            gState.putPending = 0;
            amity_log("put result", gState.putResult);
        }
        if (flags & AMITY_PF_FT_REJECT) {
            /* FILE_UPLOAD без нашего предложения: закрываем токен хоста
               ответом declined (4 поля, текст пуст) */
            char rb[80];
            if (gState.putRejectToken[0]) {
                sprintf(rb, "FILE_RESULT|%s|declined|", gState.putRejectToken);
                send_line(rb);
                gState.putRejectToken[0] = 0;
                amity_log("foreign upload rejected", 0);
            }
        }
        if (flags & AMITY_PF_FT_OFFER_GONE) {
            /* хост отозвал входящее предложение: старая ошибка по нему
               больше не актуальна */
            if (gState.ftState == AMITY_FT_UI_ERROR) {
                gState.ftState = AMITY_FT_UI_IDLE;
                gState.ftError[0] = 0;
                gFtFail = 0;
                gFtDismiss = 1;
            }
        }
        if (flags & AMITY_PF_PING) {
            char pb[64];
            long t = proto_take_ping_tick();
            sprintf(pb, "PONG|%ld|%I64d", t, utc_now());
            send_line(pb);
        }
    }

    /* очередь отправки заметки: кусок за кусок в каждом тике.  При обрыве
       бросаем очередь — повторной отправки нет, холст остаётся локально. */
    if (gNoteSending) {
        if (!gWelcomed || !net_is_connected()) {
            gNoteSending = 0;
            gState.noteSending = 0;
            amity_log("note send aborted", 0);
        } else if (gNoteChunk < NOTE_CHUNKS) {
            notes_send_chunk();
            gNoteChunk++;
        } else {
            char eb[24];
            sprintf(eb, "NOTE_END|%d", gNoteId);
            send_line(eb);
            gNoteSending = 0;
            gState.noteSending = 0;
            amity_log("note sent", gNoteId);
        }
    }

    if (gNoteSending) dirty = 1;    /* заметка уходит кусками: прогресс виден */

    /* Таймаут загрузки детальных страниц: запрос ушёл, ответа нет (хост без
       прогноза, сбой чтения статьи) — снимаем загрузку, экран покажет «-» /
       «Текст недоступен» вместо вечной «Загрузка…» */
    if (gState.wxDetailLoading && gState.wxDetailReqTick &&
        (DWORD)(now - gState.wxDetailReqTick) >= DETAIL_LOAD_TIMEOUT_MS) {
        gState.wxDetailLoading = 0;
        dirty = 1;
    }
    if (gState.newsReaderLoading && gState.newsReaderReqTick &&
        (DWORD)(now - gState.newsReaderReqTick) >= DETAIL_LOAD_TIMEOUT_MS) {
        gState.newsReaderLoading = 0;
        dirty = 1;
    }

    if (gWelcomed && net_is_connected() && (DWORD)(now - gLastPingTick) >= PING_MS) send_ping();

    /* ядро передачи файлов живёт своим таймером; после разбора строк, чтобы
       только что полученный FILE_UPLOAD успел начать отправку */
    ft_pump();

    st = net_state();
    gState.connected = (gWelcomed && st == AMITY_NET_CONNECTED) ? 1 : 0;
    if (gState.connected) {
        gState.searching = 0;
    } else if (st == AMITY_NET_DISCOVER || st == AMITY_NET_CONNECTING) {
        gState.searching = 1;
    } else if (st == AMITY_NET_CONNECTED) {
        gState.searching = 1;           /* TCP есть, WELCOME ещё нет */
    } else {
        gState.searching = 0;           /* автономный режим */
    }

    if (gState.syncTime && proto_clock_synced()) gState.localSeconds = proto_clock_now();
    else gState.localSeconds = local_clock_now();

    /* возраст синхронизации — от первого TIME за запуск (proto.cpp);
       «никогда» (0) различимо флагом syncTime на экране */
    {
        long age = proto_sync_age_sec();
        gState.lastSyncSec = (age < 0) ? 0UL : (unsigned long)age;
    }

    if ((DWORD)(now - gLastSecTick) >= 1000) {
        gLastSecTick = now;
        check_alarm();
    }

    gState.uptimeSec = (DWORD)(now - gStartTick) / 1000;

    if (net_host_addr()[0])
        setstr(gState.hostAddr, (int)sizeof gState.hostAddr, net_host_addr());
    if (net_host_name()[0])
        setstr(gState.hostName, (int)sizeof gState.hostName, net_host_name());
    if (net_local_addr()[0])
        setstr(gState.localAddr, (int)sizeof gState.localAddr, net_local_addr());
    if (net_last_error()[0])
        setstr(gState.lastError, (int)sizeof gState.lastError, net_last_error());

    alarm_sound_poll();      /* запасные гудки MessageBeep, если звука нет */

    /* Полный кадр 640x480 рисуем только при реальных изменениях, а не
       каждый тик: на 486 idle-перерисовка дорогая.  Сеть — по строкам
       (dirty стоит выше), локальные часы — раз в секунду, передача и
       отправка заметки двигаются каждый тик. */
    if (gState.localSeconds != sLastPaintSec) dirty = 1;
    if (gState.ftState != sLastFtState) dirty = 1;
    if (gState.ftBusy || gState.putPending || gState.noteSending) dirty = 1;
    if (gState.connected != sLastConn || gState.searching != sLastSearch) dirty = 1;
    if (strcmp(gState.lastError, sLastError) != 0) dirty = 1;
    if (gState.noteSavedTick &&
        (DWORD)(now - gState.noteSavedTick) < 3500) dirty = 1;  /* плашка «сохранено» */

    sLastPaintSec = gState.localSeconds;
    sLastFtState = gState.ftState;
    sLastConn = gState.connected;
    sLastSearch = gState.searching;
    strcpy(sLastError, gState.lastError);
    return dirty;
}

/* ---------- окно ---------- */

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;                       /* экран перерисовывается целиком */
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            /* Кадр всегда копируется целиком: при частичной области
               обновления BitBlt обрезался бы по ней и на экране остались бы
               куски прошлого кадра. */
            SelectClipRgn(dc, NULL);
            amity_render(dc, &gState);
            EndPaint(hwnd, &ps);
        }
        return 0;
    case WM_LBUTTONDOWN:
        {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            int act = amity_hit_test(&gState, x, y);
            /* залипший штрих (драйвер стилуса потерял WM_LBUTTONUP или
               capture отобран): финализируем, чтобы следующий жест не
               соединялся линией со старым положением пера */
            if (gPenDown) {
                gPenDown = 0;
                gPenLost = 0;
                ReleaseCapture();
                notes_save();
                gState.noteResult = -1;
                gState.noteSavedTick = GetTickCount();
            }
            if (gState.page == AMITY_PAGE_NOTES && act == AMITY_ACT_NOTE_CANVAS) {
                /* начало штриха на холсте: рисуем сами, сеть не трогаем */
                HDC dc;
                gPenDown = 1;
                gPenLost = 0;
                gPenX = x - AMITY_NOTE_X;
                gPenY = y - AMITY_NOTE_Y;
                notes_set_pixel(gPenX, gPenY, 1);
                SetCapture(hwnd);
                /* точку чернил показываем сразу, полный кадр не трогаем:
                   во время штриха полная перерисовка на 486 роняет
                   промежуточные WM_MOUSEMOVE (кривые превращаются в прямые) */
                dc = GetDC(hwnd);
                amity_note_ink(dc, &gState, gPenX, gPenY, gPenX, gPenY);
                ReleaseDC(hwnd, dc);
            } else {
                handle_action(act, x, y);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_MOUSEMOVE:
        if (gPenDown && (wp & MK_LBUTTON)) {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            int cx = x - AMITY_NOTE_X;
            int cy = y - AMITY_NOTE_Y;
            if (cx >= 0 && cx < AMITY_NOTE_W && cy >= 0 && cy < AMITY_NOTE_H) {
                if (gPenLost) {
                    /* перо вернулось на холст: новый сегмент начинаем
                       с точки входа, без линии от прежней позиции */
                    gPenX = cx;
                    gPenY = cy;
                    gPenLost = 0;
                } else if (cx != gPenX || cy != gPenY) {
                    HDC dc;
                    notes_line(gPenX, gPenY, cx, cy, 1);
                    /* только повреждённый прямоугольник сегмента: чернила
                       пишутся в буфер кадра и копируются малым BitBlt */
                    dc = GetDC(hwnd);
                    amity_note_ink(dc, &gState, gPenX, gPenY, cx, cy);
                    ReleaseDC(hwnd, dc);
                    gPenX = cx;
                    gPenY = cy;
                }
            } else {
                /* перо ушло за холст: чернила не продолжаем */
                gPenLost = 1;
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (gPenDown) {
            gPenDown = 0;
            gPenLost = 0;
            ReleaseCapture();
            notes_save();                    /* атомарно, только локально */
            gState.noteResult = -1;
            gState.noteSavedTick = GetTickCount();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        /* capture отобран без WM_LBUTTONUP: обрываем штрих в текущей точке
           и сохраняем холст, иначе перо «залипло» бы и рисовало случайные
           линии от старой позиции */
        if (gPenDown) {
            gPenDown = 0;
            gPenLost = 0;
            notes_save();
            gState.noteResult = -1;
            gState.noteSavedTick = GetTickCount();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_TIMER:
        if (wp == TIMER_TICK) {
            /* Во время активного штриха полный кадр не перерисовываем:
               на 486 это роняет промежуточные WM_MOUSEMOVE (кривые
               превращаются в прямые).  Сегмент уже показан малым BitBlt;
               исключение — звонящий будильник, ему кадр нужен. */
            if (!gPenDown || gState.alarmRinging) {
                if (app_tick()) InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) DestroyWindow(hwnd);
        else if (gState.page == AMITY_PAGE_ALARM_EDIT) {
            /* ввод времени цифрами: ЧЧ:ММ, Enter сохраняет */
            if (wp >= '0' && wp <= '9') {
                alarm_edit_digit((int)(wp - '0'));
                InvalidateRect(hwnd, NULL, FALSE);
            } else if (wp == VK_RETURN) {
                alarm_edit_save();
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_TICK);
        alarm_sound_stop();         /* будильник замолкает при выходе */
        ft_cancel();                /* закрыть сеанс передачи до выключения сети */
        net_shutdown();
        amity_shutdown();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASSA wc;
    MSG msg;
    HDC refDc;
    AmityNetConfig cfg;

    (void)hPrev;
    (void)lpCmd;
    (void)nShow;

    memset(&gState, 0, sizeof gState);
    gState.page = AMITY_PAGE_HOME;
    gState.macroResult = -1;
    gState.calSelectedDay = 1;
    gState.clientVersion = AMITY_CLIENT_VERSION;
    gState.syncTime = 0;
    proto_reset(&gState);

    amity_log("start", 0);

    /* локальные часы и будильник доступны до сети */
    local_clock_anchor();
    store_load_alarm(&gState, &gLastRingDay);
    store_load_ui(&gState.lang, &gState.theme);   /* язык и тема: [ui] Lang=, Theme= */
    gState.page = store_load_page();
    notes_load();                        /* холст заметок — с диска, если есть */

    /* каталог приложения и INBOX для передач; откат доступен под загрузчиком */
    ft_dirs();
    ft_ensure_inbox();
    ft_upd_rollback();

    /* Готовый локальный пакет обновления (скачан ранее; разрыв или
       перезагрузка до установки): «Установить» доступен без сети.  Целостность
       тела проверена при передаче; подпись и версию проверит загрузчик по
       INSTALL.REQ.  Заголовок не читается — пакета нет или он битый. */
    gState.updVersion = ft_pkg_version();
    gState.updReady = (gState.updVersion > 0);

    refDc = GetDC(NULL);
    amity_init(refDc);
    ReleaseDC(NULL, refDc);

    store_load_net(&cfg);
    net_set_broadcast(cfg.broadcast);
    net_set_fallback(cfg.host, cfg.port);
    net_set_discover_port(cfg.discoverPort);
    if (!net_start()) amity_log("no network: autonomous mode", 0);

    memset(&wc, 0, sizeof wc);
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = AMITY_CLASS;
    if (!RegisterClassA(&wc)) {
        amity_log("register class failed", (int)GetLastError());
        net_shutdown();
        amity_shutdown();
        return 1;
    }

    /* Без рамки, 640x480 в 1:1.  На планшете экран ровно 640x480, и окно
       занимает его целиком; на большем экране (эмулятор, тесты) окно
       центрируется, а холст рисуется без масштабирования — координаты тапа
       совпадают с клиентскими, поправка на сдвиг не нужна. */
    {
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        int wx = (sw - AMITY_W) / 2;
        int wy = (sh - AMITY_H) / 2;
        if (wx < 0) wx = 0;
        if (wy < 0) wy = 0;
        gWnd = CreateWindowExA(WS_EX_APPWINDOW, AMITY_CLASS, "AmityLink", WS_POPUP,
                               wx, wy, AMITY_W, AMITY_H, NULL, NULL, hInst, NULL);
    }
    if (!gWnd) {
        amity_log("create window failed", (int)GetLastError());
        net_shutdown();
        amity_shutdown();
        return 1;
    }
    ShowWindow(gWnd, SW_SHOW);
    UpdateWindow(gWnd);

    gStartTick = GetTickCount();
    gLastPingTick = gStartTick;
    gLastSecTick = gStartTick;
    SetTimer(gWnd, TIMER_TICK, TICK_MS, NULL);

    /* Загрузчик ждёт подтверждения готовности (AMITY_READY_EVENT задаёт
       только он).  Сигнал локальный: окно, таймер и состояние уже на месте,
       сеть не нужна.  Переменной нет — клиент запущен не загрузчиком. */
    {
        char env[64];
        DWORD len = GetEnvironmentVariableA("AMITY_READY_EVENT", env,
                                            (DWORD)sizeof env);
        if (len > 0 && len < (DWORD)sizeof env) {
            HANDLE ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, env);
            if (ev) {
                SetEvent(ev);
                CloseHandle(ev);
                amity_log("ready signaled", 0);
            }
        }
    }

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    amity_log("exit", 0);
    return 0;
}
