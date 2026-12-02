/* Оффлайн-тест разбора протокола AmityLink.
   Сеть и файлы не нужны: подаём строки в proto_handle_line и проверяем
   получившиеся поля AmityState. Отдельный EXE собирается
   tools/proto_test/build.bat. */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "proto.h"

static int gChecks;
static int gFail;

/* ---------- проверки ---------- */

static void ok(int cond, const char *what)
{
    gChecks++;
    if (!cond) {
        gFail++;
        printf("FAIL %s\n", what);
    }
}

static void eq_int(int got, int want, const char *what)
{
    gChecks++;
    if (got != want) {
        gFail++;
        printf("FAIL %s: got %d want %d\n", what, got, want);
    }
}

static void eq_i64(__int64 got, __int64 want, const char *what)
{
    gChecks++;
    if (got != want) {
        gFail++;
        printf("FAIL %s: got %I64d want %I64d\n", what, got, want);
    }
}

static void eq_str(const char *got, const char *want, const char *what)
{
    gChecks++;
    if (strcmp(got, want) != 0) {
        gFail++;
        printf("FAIL %s: got \"%s\" want \"%s\"\n", what, got, want);
    }
}

static void fresh(AmityState *s)
{
    memset(s, 0, sizeof *s);
    proto_reset(s);
    proto_take_flags();
}

static int feed(AmityState *s, const char *line)
{
    return proto_handle_line(s, line);
}

/* ---------- TIME и PONG ---------- */

static void test_time(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "TIME|1542100000|180|0730|1\r\n");
    eq_int(rc, AMITY_LINE_OK, "TIME rc");
    eq_i64(s->localSeconds, (__int64)1542100000 + 180 * 60, "TIME localSeconds");
    eq_int(s->utcOffsetMin, 180, "TIME offset");
    eq_int(s->syncTime, 1, "TIME sync flag");
    ok(proto_sync_age_sec() >= 0 && proto_sync_age_sec() < 2, "TIME fresh sync age");
    eq_int(s->alarmEnabled, 1, "TIME alarm enabled");
    eq_int(s->alarmHour, 7, "TIME alarm hour");
    eq_int(s->alarmMin, 30, "TIME alarm min");
    eq_int(proto_take_flags() & AMITY_PF_TIME, AMITY_PF_TIME, "TIME flag");

    /* повторный TIME не переставляет часы: ход идёт от первой коррекции,
       но поля будильника продолжают применяться */
    {
        __int64 before = proto_clock_now();
        rc = feed(s, "TIME|1542100000|-300|0815|1");
        eq_int(rc, AMITY_LINE_OK, "TIME repeat rc");
        eq_int(s->utcOffsetMin, 180, "TIME repeat keeps offset");
        eq_int(s->alarmHour, 8, "TIME repeat alarm applied");
        eq_int(s->alarmMin, 15, "TIME repeat alarm min applied");
        ok(proto_clock_now() >= before && proto_clock_now() - before < 3,
           "TIME repeat no clock jump");
        eq_int(proto_take_flags() & AMITY_PF_SAVE_ALARM, AMITY_PF_SAVE_ALARM,
               "TIME repeat save alarm flag");
    }

    /* пустое HHMM выключает будильник (поля применяются и после фиксации) */
    rc = feed(s, "TIME|1542100000|180||0");
    eq_int(rc, AMITY_LINE_OK, "TIME empty alarm rc");
    eq_int(s->alarmEnabled, 0, "TIME empty alarm disabled");

    /* мусор в числе не меняет часы */
    rc = feed(s, "TIME|abc|180|0730|1");
    eq_int(rc, AMITY_LINE_BAD, "TIME bad epoch rc");

    rc = feed(s, "TIME|1542100000|9999|0730|1");
    eq_int(rc, AMITY_LINE_BAD, "TIME bad offset rc");
}

static void test_pong(AmityState *s)
{
    int rc;

    fresh(s);
    feed(s, "TIME|1542100000|180|0730|1");
    rc = feed(s, "PONG|42|1542100300");
    eq_int(rc, AMITY_LINE_OK, "PONG rc");
    /* PONG после первой коррекции часы не переставляет */
    ok(proto_clock_now() >= (__int64)1542100000 + 180 * 60 &&
       proto_clock_now() < (__int64)1542100000 + 180 * 60 + 3,
       "PONG after TIME keeps clock");
    eq_int(s->syncTime, 1, "PONG after TIME sync flag stays");

    /* до первого TIME PONG часы не ставит: только замер задержки */
    fresh(s);
    proto_note_ping_send(42);
    rc = feed(s, "PONG|42|1542100300");
    eq_int(rc, AMITY_LINE_OK, "PONG pre-TIME rc");
    ok(s->latencyMs >= 0 && s->latencyMs < 60000, "PONG pre-TIME latency");
    eq_int(proto_clock_synced(), 0, "PONG pre-TIME no clock sync");
    eq_int(s->syncTime, 0, "PONG pre-TIME sync flag off");
    eq_int((int)proto_sync_age_sec(), -1, "PONG pre-TIME age -1");

    rc = feed(s, "PONG|x|1");
    eq_int(rc, AMITY_LINE_BAD, "PONG bad tick rc");
}

/* Строгое правило: часы ставит только первый корректный TIME за запуск.
   ALARM и PONG, пришедшие до него, применяют настройки/замеряют задержку,
   но ход не трогают; первый TIME после них всё равно ставит часы. */
static void test_pre_time_alarm_pong(AmityState *s)
{
    int rc;

    fresh(s);

    /* запуск офлайн: первым пришёл ALARM (настройки хранятся локально) */
    rc = feed(s, "ALARM|1542100000|180|0715|2026|12|1");
    eq_int(rc, AMITY_LINE_OK, "pre-TIME ALARM rc");
    eq_int(s->alarmEnabled, 1, "pre-TIME ALARM applied");
    eq_int(s->alarmHour, 7, "pre-TIME ALARM hour");
    eq_int(s->alarmMin, 15, "pre-TIME ALARM min");
    eq_int(proto_clock_synced(), 0, "pre-TIME ALARM no clock sync");
    eq_int(s->syncTime, 0, "pre-TIME ALARM sync flag off");
    eq_int((int)proto_sync_age_sec(), -1, "pre-TIME ALARM age -1");

    /* PONG до TIME: задержка измеряется, часы не ставятся */
    proto_note_ping_send(3);
    rc = feed(s, "PONG|3|1542100300");
    eq_int(rc, AMITY_LINE_OK, "pre-TIME PONG rc");
    ok(s->latencyMs >= 0 && s->latencyMs < 60000, "pre-TIME PONG latency");
    eq_int(proto_clock_synced(), 0, "pre-TIME PONG no clock sync");
    eq_int(s->syncTime, 0, "pre-TIME PONG sync flag off");
    eq_int((int)proto_sync_age_sec(), -1, "pre-TIME PONG age -1");

    /* первый TIME после них ставит часы и фиксирует смещение */
    rc = feed(s, "TIME|1542100000|180|0730|1");
    eq_int(rc, AMITY_LINE_OK, "first TIME after pre rc");
    eq_int(proto_clock_synced(), 1, "first TIME syncs after pre");
    eq_i64(s->localSeconds, (__int64)1542100000 + 180 * 60,
           "first TIME localSeconds after pre");
    eq_int(s->utcOffsetMin, 180, "first TIME offset after pre");
    eq_int(s->syncTime, 1, "first TIME sync flag after pre");
}

/* Часы ставятся один раз за запуск (первый корректный TIME); повторные
   TIME и «переподключения» (без proto_reset) ход не трогают, поля
   будильника применяются всегда.  Сценарий планшета: запуск офлайн,
   потом первая связь — TIME с этого соединения ставит часы. */
static void test_clock_lock(AmityState *s)
{
    __int64 t0, t1;
    int rc;

    fresh(s);
    eq_int(proto_clock_synced(), 0, "clock unsynced before first TIME");

    /* первая связь (запуск офлайн): TIME ставит часы */
    rc = feed(s, "TIME|1542100000|180|0730|1");
    eq_int(rc, AMITY_LINE_OK, "first TIME rc");
    eq_int(proto_clock_synced(), 1, "clock synced after first TIME");
    eq_int(s->utcOffsetMin, 180, "first TIME offset");
    t0 = proto_clock_now();

    /* переподключение: новый TIME с другим эпохом/смещением ход не меняет,
       будильник и смещение сохраняются */
    rc = feed(s, "TIME|1542100000|0|0800|1");
    eq_int(rc, AMITY_LINE_OK, "reconnect TIME rc");
    t1 = proto_clock_now();
    ok(t1 >= t0 && t1 - t0 < 3, "reconnect TIME keeps clock running");
    eq_int(s->utcOffsetMin, 180, "reconnect TIME keeps offset");
    eq_int(s->alarmHour, 8, "reconnect TIME alarm applied");
    eq_int(s->syncTime, 1, "reconnect TIME sync flag");

    /* ALARM после фиксации тоже не переставляет часы */
    rc = feed(s, "ALARM|1542100000|0|0900|2026|12|1");
    eq_int(rc, AMITY_LINE_OK, "ALARM after lock rc");
    t1 = proto_clock_now();
    ok(t1 >= t0 && t1 - t0 < 4, "ALARM after lock keeps clock");
    eq_int(s->alarmHour, 9, "ALARM after lock fields applied");

    /* ещё одно переподключение: снова без скачка */
    rc = feed(s, "TIME|1542100000|120|0730|1");
    eq_int(rc, AMITY_LINE_OK, "second reconnect TIME rc");
    t1 = proto_clock_now();
    ok(t1 >= t0 && t1 - t0 < 5, "second reconnect keeps clock");
    eq_int(s->utcOffsetMin, 180, "second reconnect keeps offset");
}

/* ---------- диагностика ---------- */

static void test_diag(AmityState *s)
{
    fresh(s);
    eq_int(s->lastSyncSec, 0, "diag: never synced field");
    eq_int((int)proto_sync_age_sec(), -1, "diag: never synced age");
    eq_int(s->latencyMs, -1, "diag: latency cleared on reset");

    /* PONG на чужой номер не измеряет задержку */
    s->latencyMs = -1;
    proto_note_ping_send(7);
    feed(s, "PONG|8|1542100300");
    eq_int(s->latencyMs, -1, "diag: foreign PONG not measured");

    /* PONG на свой номер даёт задержку; часы PONG не трогает */
    s->latencyMs = -1;
    s->lastSyncSec = 0;
    proto_note_ping_send(9);
    feed(s, "PONG|9|1542100300");
    ok(s->latencyMs >= 0 && s->latencyMs < 60000, "diag: latency sane");
    eq_int(proto_clock_synced(), 0, "diag: PONG no clock sync");
    eq_int(s->syncTime, 0, "diag: PONG no sync flag");

    /* повторный PONG с тем же номером задержку не переписывает */
    s->latencyMs = -1;
    feed(s, "PONG|9|1542100300");
    eq_int(s->latencyMs, -1, "diag: no double measure");

    /* новая сессия: сброс ожидания PONG, чужой ответ своим не сочтём */
    s->latencyMs = -1;
    proto_note_ping_send(11);
    proto_reset_ping();
    feed(s, "PONG|11|1542100300");
    eq_int(s->latencyMs, -1, "diag: reset ping ignores stale PONG");
}

/* ---------- ALARM ---------- */

static void test_alarm(AmityState *s)
{
    int rc, flags;

    fresh(s);
    rc = feed(s, "ALARM|1542100000|180|0715|2026|12|1");
    eq_int(rc, AMITY_LINE_OK, "ALARM rc");
    eq_int(s->alarmEnabled, 1, "ALARM enabled");
    eq_int(s->alarmHour, 7, "ALARM hour");
    eq_int(s->alarmMin, 15, "ALARM min");
    eq_int(s->alarmDateY, 2026, "ALARM year");
    eq_int(s->alarmDateM, 12, "ALARM month");
    eq_int(s->alarmDateD, 1, "ALARM day");
    flags = proto_take_flags();
    eq_int(flags & AMITY_PF_SAVE_ALARM, AMITY_PF_SAVE_ALARM, "ALARM save flag");
    /* ALARM часы не ставит: синхронизация — только от первого TIME */
    eq_int(proto_clock_synced(), 0, "ALARM no clock sync");
    eq_int((int)proto_sync_age_sec(), -1, "ALARM age stays -1");

    /* пустое HHMM — выключен */
    rc = feed(s, "ALARM|1542100000|180||2026|12|1");
    eq_int(rc, AMITY_LINE_OK, "ALARM empty rc");
    eq_int(s->alarmEnabled, 0, "ALARM empty disabled");

    /* неполная строка */
    rc = feed(s, "ALARM|1542100000|180");
    eq_int(rc, AMITY_LINE_BAD, "ALARM short rc");

    /* неверная дата */
    rc = feed(s, "ALARM|1542100000|180|0715|2026|13|1");
    eq_int(rc, AMITY_LINE_BAD, "ALARM bad month rc");
}

/* ---------- календарь ---------- */

static void test_calendar(AmityState *s)
{
    int rc, i, calCount;

    fresh(s);
    rc = feed(s, "CAL_BEGIN|2026|12");
    eq_int(rc, AMITY_LINE_OK, "CAL_BEGIN rc");
    eq_int(s->calYear, 2026, "CAL_BEGIN year");
    eq_int(s->calMonth, 12, "CAL_BEGIN month");
    eq_int(s->calLoading, 1, "CAL_BEGIN loading");
    eq_int(s->calCount, 0, "CAL_BEGIN empty");

    feed(s, "CAL_DAY|1|\xC2\xF1\xF2\xF0\xE5\xF7\xE0 \xF1 \xEA\xEE\xEC\xE0\xED\xE4\xEE\xE9");
    feed(s, "CAL_DAY|1|\xCE\xE1\xED\xEE\xE2\xE8\xF2\xFC \xF1\xE1\xEE\xF0\xEA\xF3");
    feed(s, "CAL_DAY|5|\xCA\xF3\xEF\xE8\xF2\xFC \xEA\xE0\xF0\xF2\xF0\xE8\xE4\xE6");
    eq_int(s->calCount, 3, "CAL_DAY count");
    eq_int(s->cal[0].day, 1, "CAL_DAY day 0");
    eq_int(s->cal[0].year, 2026, "CAL_DAY year 0");
    eq_int(s->cal[0].month, 12, "CAL_DAY month 0");
    eq_str(s->cal[0].text, "\xC2\xF1\xF2\xF0\xE5\xF7\xE0 \xF1 \xEA\xEE\xEC\xE0\xED\xE4\xEE\xE9", "CAL_DAY text 0");
    eq_str(s->cal[1].text, "\xCE\xE1\xED\xEE\xE2\xE8\xF2\xFC \xF1\xE1\xEE\xF0\xEA\xF3", "CAL_DAY text 1");
    eq_int(s->cal[2].day, 5, "CAL_DAY day 2");

    rc = feed(s, "CAL_END");
    eq_int(rc, AMITY_LINE_OK, "CAL_END rc");
    eq_int(s->calLoading, 0, "CAL_END loading off");
    eq_int(s->calSelectedDay, 1, "CAL_END selected keeps event day");

    /* событий в выбранном дне нет — выбираем первый день с событиями */
    feed(s, "CAL_BEGIN|2027|1");
    feed(s, "CAL_DAY|12|\xCE\xF2\xF7\xB8\xF2");
    feed(s, "CAL_DAY|20|\xCF\xEB\xE0\xED\xB8\xF0\xEA\xE0");
    feed(s, "CAL_END");
    eq_int(s->calSelectedDay, 12, "CAL_END picks first event day");

    /* переполнение списка не ломает память */
    feed(s, "CAL_BEGIN|2027|2");
    for (i = 0; i < 60; i++)
        feed(s, "CAL_DAY|1|\xD1\xEE\xE1\xFB\xF2\xE8\xE5");
    calCount = s->calCount;
    eq_int(calCount, AMITY_MAX_CAL, "CAL_DAY capped at AMITY_MAX_CAL");
}

static void test_calendar_pipe(AmityState *s)
{
    int rc;

    fresh(s);
    feed(s, "CAL_BEGIN|2026|12");
    rc = feed(s, "CAL_DAY|3|A|B");
    eq_int(rc, AMITY_LINE_OK, "CAL_DAY pipe rc");
    eq_int(s->cal[0].day, 3, "CAL_DAY pipe day");
    eq_str(s->cal[0].text, "A|B", "CAL_DAY pipe text kept whole");

    /* событие с '|' в CP1251 */
    feed(s, "CAL_DAY|4|\xF1\xEC\xE5\xED\xE0: 10|12");
    eq_str(s->cal[1].text, "\xF1\xEC\xE5\xED\xE0: 10|12", "CAL_DAY pipe cp1251 text");

    rc = feed(s, "CAL_DAY|32|\xD1\xEB\xE8\xF8\xEA\xEE\xEC \xE1\xEE\xEB\xFC\xF8\xEE\xE9 \xE4\xE5\xED\xFC");
    eq_int(rc, AMITY_LINE_BAD, "CAL_DAY bad day rc");

    rc = feed(s, "CAL_DAY");
    eq_int(rc, AMITY_LINE_BAD, "CAL_DAY without fields rc");
}

/* ---------- макросы ---------- */

static void test_macros(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "MACROS_BEGIN|2");
    eq_int(rc, AMITY_LINE_OK, "MACROS_BEGIN rc");
    eq_int(s->macroCount, 0, "MACROS_BEGIN clears list");

    rc = feed(s, "MACRO_DEF|10|FL Studio|play");
    eq_int(rc, AMITY_LINE_OK, "MACRO_DEF rc");
    rc = feed(s, "MACRO_DEF|11|\xC1\xF0\xE0\xF3\xE7\xE5\xF0|browser");
    eq_int(rc, AMITY_LINE_OK, "MACRO_DEF cp1251 rc");
    rc = feed(s, "MACROS_END");
    eq_int(rc, AMITY_LINE_OK, "MACROS_END rc");

    eq_int(s->macroCount, 2, "macro count");
    eq_int(s->macros[0].id, 10, "macro id 0");
    eq_str(s->macros[0].label, "FL Studio", "macro label 0");
    eq_int(s->macros[0].icon, 0, "macro icon 0 (play)");
    eq_int(s->macros[1].id, 11, "macro id 1");
    eq_str(s->macros[1].label, "\xC1\xF0\xE0\xF3\xE7\xE5\xF0", "macro label 1");
    eq_int(s->macros[1].icon, 1, "macro icon 1 (browser)");

    /* подпись без иконки: всё поле считается подписью */
    feed(s, "MACROS_BEGIN|1");
    feed(s, "MACRO_DEF|12|\xD2\xE5\xF0\xEC\xE8\xED\xE0\xEB");
    eq_str(s->macros[0].label, "\xD2\xE5\xF0\xEC\xE8\xED\xE0\xEB", "macro label without icon");
    eq_int(s->macros[0].icon, 0, "macro icon default");
}

static void test_macro_result(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "MACRO_RESULT|10|ok|\xE7\xE0\xEF\xF3\xF9\xE5\xED\xEE");
    eq_int(rc, AMITY_LINE_OK, "MACRO_RESULT ok rc");
    eq_int(s->macroResult, 0, "MACRO_RESULT ok value");
    eq_int(s->macroResultId, 10, "MACRO_RESULT ok id");

    rc = feed(s, "MACRO_RESULT|11|error|\xF1\xE1\xEE\xE9");
    eq_int(rc, AMITY_LINE_OK, "MACRO_RESULT error rc");
    eq_int(s->macroResult, 1, "MACRO_RESULT error value");
    eq_int(s->macroResultId, 11, "MACRO_RESULT error id");

    rc = feed(s, "MACRO_RESULT|bad|ok|x");
    eq_int(rc, AMITY_LINE_BAD, "MACRO_RESULT bad id rc");
}

/* ---------- WELCOME и PING ---------- */

static void test_welcome(AmityState *s)
{
    int rc, flags;

    fresh(s);
    rc = feed(s, "WELCOME|AmityLink|1|DESKTOP-AMITY|47891");
    eq_int(rc, AMITY_LINE_OK, "WELCOME rc");
    eq_str(s->hostName, "DESKTOP-AMITY", "WELCOME host name");
    flags = proto_take_flags();
    eq_int(flags & AMITY_PF_WELCOME, AMITY_PF_WELCOME, "WELCOME flag");

    rc = feed(s, "WELCOME|AmityLink|1|DESKTOP");
    eq_int(rc, AMITY_LINE_BAD, "WELCOME short rc");
}

static void test_ping(AmityState *s)
{
    int rc, flags;
    long tick;

    fresh(s);
    rc = feed(s, "PING|77|1542100000");
    eq_int(rc, AMITY_LINE_OK, "incoming PING rc");
    flags = proto_take_flags();
    eq_int(flags & AMITY_PF_PING, AMITY_PF_PING, "PING flag");
    tick = proto_take_ping_tick();
    eq_int((int)tick, 77, "PING tick");
}

/* ---------- расширения v102 ---------- */

static void test_feature(AmityState *s)
{
    int rc, flags;

    fresh(s);
    rc = feed(s, "FEATURE|1");
    eq_int(rc, AMITY_LINE_OK, "FEATURE rc");
    eq_int(s->featureOn, 1, "FEATURE on");
    flags = proto_take_flags();
    eq_int(flags & AMITY_PF_FEATURE, AMITY_PF_FEATURE, "FEATURE flag");

    rc = feed(s, "FEATURE|0");
    eq_int(rc, AMITY_LINE_BAD, "FEATURE bad value rc");
    rc = feed(s, "FEATURE|2");
    eq_int(rc, AMITY_LINE_BAD, "FEATURE 2 rc");
    eq_int(s->featureOn, 1, "FEATURE stays on after bad");
}

static void test_wx(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "WX|1|+21|\xd1\xee\xeb\xed\xe5\xf7\xed\xee");
    eq_int(rc, AMITY_LINE_OK, "WX rc");
    eq_int(s->weatherValid, 1, "WX valid");
    eq_str(s->weatherTemp, "+21", "WX temp");
    eq_str(s->weatherText, "\xd1\xee\xeb\xed\xe5\xf7\xed\xee", "WX text");

    rc = feed(s, "WX|0|-7|\xef\xe0\xf1\xec\xf3\xf0\xed\xee");
    eq_int(rc, AMITY_LINE_OK, "WX invalid rc");
    eq_int(s->weatherValid, 0, "WX invalid flag");
    eq_str(s->weatherTemp, "-7", "WX minus temp");

    rc = feed(s, "WX|2|0|ok");
    eq_int(rc, AMITY_LINE_BAD, "WX bad valid rc");

    rc = feed(s, "WX|1|0|12345678901234567890123456789012345678901234567890123");
    eq_int(rc, AMITY_LINE_FIELD_LONG, "WX long condition rc");
}

static void test_news(AmityState *s)
{
    int rc;

    fresh(s);
    /* каскад целиком */
    feed(s, "NEWS_BEGIN");
    feed(s, "NEWS_ITEM|\xc2\xe5\xf1\xf2\xe8|Habr|09:20");
    feed(s, "NEWS_ITEM|\xd1\xe8\xf1\xf2\xe5\xec\xe0 \xe2 \xf1\xe5\xf2\xe8|3DNews|");
    rc = feed(s, "NEWS_END");
    eq_int(rc, AMITY_LINE_OK, "NEWS_END rc");
    eq_int(s->newsCount, 2, "NEWS staged count");
    eq_str(s->news[0].title, "\xc2\xe5\xf1\xf2\xe8", "NEWS title 0");
    eq_str(s->news[0].source, "Habr", "NEWS source 0");
    eq_str(s->news[0].when, "09:20", "NEWS when 0");
    eq_str(s->news[1].when, "", "NEWS empty when");

    /* обрыв посреди каскада: старый список не тронут */
    feed(s, "NEWS_BEGIN");
    feed(s, "NEWS_ITEM|one|A|10:00");
    eq_int(s->newsCount, 2, "NEWS aborted staging keeps old list");

    /* успешный каскад перезаписывает */
    feed(s, "NEWS_BEGIN");
    feed(s, "NEWS_ITEM|two|B|11:00");
    feed(s, "NEWS_END");
    eq_int(s->newsCount, 1, "NEWS replace count");
    eq_str(s->news[0].title, "two", "NEWS replace title");

    /* элемент вне каскада игнорируется */
    fresh(s);
    rc = feed(s, "NEWS_ITEM|x|y|12:00");
    eq_int(rc, AMITY_LINE_OK, "NEWS item outside staging rc");
    eq_int(s->newsCount, 0, "NEWS item outside staging ignored");

    /* заголовок длиннее 95 байт */
    {
        char big[AMITY_MAX_LINE];
        int i;
        feed(s, "NEWS_BEGIN");
        strcpy(big, "NEWS_ITEM|");
        for (i = 0; i < 100; i++) big[10 + i] = 'A';
        big[10 + 100] = 0;
        strcat(big, "|s|12:00");
        rc = feed(s, big);
        eq_int(rc, AMITY_LINE_FIELD_LONG, "NEWS long title rc");
        eq_int(s->newsCount, 0, "NEWS long title no stage entry");
    }
}

static void test_playback(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "PLAYBACK|2147483647|1|68|252|1|Deep Purple - Child in Time");
    eq_int(rc, AMITY_LINE_OK, "PLAYBACK rc");
    eq_int((int)s->trackGen, 2147483647, "PLAYBACK max gen");
    eq_int(s->trackPlaying, 1, "PLAYBACK playing");
    eq_int(s->trackPosSec, 68, "PLAYBACK pos");
    eq_int(s->trackLenSec, 252, "PLAYBACK len");
    eq_int(s->trackSeekable, 1, "PLAYBACK seekable");
    eq_str(s->track, "Deep Purple - Child in Time", "PLAYBACK title");
    eq_int(s->trackValid, 1, "PLAYBACK valid");

    /* пустой заголовок — трека нет */
    rc = feed(s, "PLAYBACK|1|0|0|0|0|");
    eq_int(rc, AMITY_LINE_OK, "PLAYBACK empty title rc");
    eq_int(s->trackValid, 0, "PLAYBACK empty title invalid");

    /* generation вне 31-битного диапазона */
    rc = feed(s, "PLAYBACK|2147483648|0|0|0|0|x");
    eq_int(rc, AMITY_LINE_BAD, "PLAYBACK gen overflow rc");
    rc = feed(s, "PLAYBACK|9999999999|0|0|0|0|x");
    eq_int(rc, AMITY_LINE_BAD, "PLAYBACK gen 10-digit rc");
    rc = feed(s, "PLAYBACK|12345678901|0|0|0|0|x");
    eq_int(rc, AMITY_LINE_BAD, "PLAYBACK gen 11-digit rc");

    /* плохие значения флагов */
    rc = feed(s, "PLAYBACK|1|2|0|0|0|x");
    eq_int(rc, AMITY_LINE_BAD, "PLAYBACK bad playing rc");
    rc = feed(s, "PLAYBACK|1|0|5|0|2|x");
    eq_int(rc, AMITY_LINE_BAD, "PLAYBACK bad seekable rc");

    /* заголовок длиннее 95 байт */
    {
        char big[AMITY_MAX_LINE];
        int i;
        strcpy(big, "PLAYBACK|1|0|0|0|0|");
        for (i = 0; i < 100; i++) big[19 + i] = 'B';
        big[19 + 100] = 0;
        rc = feed(s, big);
        eq_int(rc, AMITY_LINE_FIELD_LONG, "PLAYBACK long title rc");
    }
}

static void test_cal_events(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "CAL_EVENTS_BEGIN|2026|12|1|0|9");
    eq_int(rc, AMITY_LINE_OK, "CAL_EVENTS_BEGIN rc");
    eq_int(s->calEventsYear, 2026, "CE year");
    eq_int(s->calEventsMonth, 12, "CE month");
    eq_int(s->calEventsDay, 1, "CE day");
    eq_int(s->calEventsOffset, 0, "CE offset");
    eq_int(s->calEventsTotal, 9, "CE total");
    eq_int(s->calEventsLoading, 1, "CE loading");

    feed(s, "CAL_EVENT|\xc2\xf1\xf2\xf0\xe5\xf7\xe0 \xf1 \xea\xee\xec\xe0\xed\xe4\xee\xe9");
    feed(s, "CAL_EVENT|\xce\xe1\xed\xee\xe2\xe8\xf2\xfc \xf1\xe1\xee\xf0\xea\xf3");
    feed(s, "CAL_EVENT|a|b");
    rc = feed(s, "CAL_EVENTS_END");
    eq_int(rc, AMITY_LINE_OK, "CAL_EVENTS_END rc");
    eq_int(s->calEventsLoading, 0, "CE loading off");
    eq_int(s->calEventsCount, 3, "CE count");
    eq_str(s->calEvents[0], "\xc2\xf1\xf2\xf0\xe5\xf7\xe0 \xf1 \xea\xee\xec\xe0\xed\xe4\xee\xe9", "CE text 0");
    eq_str(s->calEvents[2], "a|b", "CE pipe text");

    /* неверные поля */
    rc = feed(s, "CAL_EVENTS_BEGIN|2026|13|1|0|1");
    eq_int(rc, AMITY_LINE_BAD, "CE bad month rc");
    rc = feed(s, "CAL_EVENTS_BEGIN|2026|12|1|-1|1");
    eq_int(rc, AMITY_LINE_BAD, "CE bad offset rc");

    /* текст длиннее 71 байта */
    {
        char big[AMITY_MAX_LINE];
        int i;
        strcpy(big, "CAL_EVENT|");
        for (i = 0; i < 80; i++) big[10 + i] = 'C';
        big[10 + 80] = 0;
        rc = feed(s, big);
        eq_int(rc, AMITY_LINE_FIELD_LONG, "CE long text rc");
    }
}

static void test_note_result(AmityState *s)
{
    int rc;

    fresh(s);
    rc = feed(s, "NOTE_RESULT|5|ok|\xef\xf0\xe8\xed\xff\xf2\xee");
    eq_int(rc, AMITY_LINE_OK, "NOTE_RESULT ok rc");
    eq_int(s->noteResult, 0, "NOTE_RESULT ok value");
    eq_int(s->noteResultId, 5, "NOTE_RESULT ok id");
    eq_str(s->noteResultText, "\xef\xf0\xe8\xed\xff\xf2\xee", "NOTE_RESULT ok text");

    rc = feed(s, "NOTE_RESULT|6|error|\xe2\xf0\xe5\xec\xff \xed\xe5\xf2");
    eq_int(rc, AMITY_LINE_OK, "NOTE_RESULT error rc");
    eq_int(s->noteResult, 1, "NOTE_RESULT error value");
    eq_int(s->noteResultId, 6, "NOTE_RESULT error id");

    rc = feed(s, "NOTE_RESULT|0|ok|x");
    eq_int(rc, AMITY_LINE_BAD, "NOTE_RESULT zero id rc");
    rc = feed(s, "NOTE_RESULT|x|ok|x");
    eq_int(rc, AMITY_LINE_BAD, "NOTE_RESULT bad id rc");
}

/* ---------- ошибки ---------- */

static void test_errors(AmityState *s)
{
    char big[700];
    int rc, i, n;

    fresh(s);
    rc = feed(s, "");
    eq_int(rc, AMITY_LINE_EMPTY, "empty line rc");
    rc = feed(s, "\r\n");
    eq_int(rc, AMITY_LINE_EMPTY, "empty crlf rc");

    rc = feed(s, "\xEC\xF3\xF1\xEE\xF0 \xE1\xE5\xE7 \xF0\xE0\xE7\xE4\xE5\xEB\xE8\xF2\xE5\xEB\xE5\xE9");
    eq_int(rc, AMITY_LINE_UNKNOWN, "garbage rc");
    eq_int(s->calCount, 0, "garbage leaves state");

    rc = feed(s, "FOO|1|2");
    eq_int(rc, AMITY_LINE_UNKNOWN, "unknown command rc");

    /* слишком длинное поле */
    strcpy(big, "MACRO_DEF|12|");
    n = (int)strlen(big);
    for (i = 0; i < 200; i++) big[n + i] = 'A';
    big[n + 200] = 0;
    strcat(big, "|play");
    rc = feed(s, big);
    eq_int(rc, AMITY_LINE_FIELD_LONG, "long field rc");
    eq_int(s->macroCount, 0, "long field leaves macro list");

    /* слишком длинная строка */
    for (i = 0; i < 600; i++) big[i] = 'A';
    big[600] = 0;
    rc = feed(s, big);
    eq_int(rc, AMITY_LINE_FIELD_LONG, "long line rc");

    /* NULL не должен ронять клиент */
    rc = feed(s, NULL);
    eq_int(rc, AMITY_LINE_BAD, "null line rc");

    /* обрезанная команда */
    rc = feed(s, "TIME");
    eq_int(rc, AMITY_LINE_BAD, "short TIME rc");
}

/* ---------- передача файлов (хост v103) ----------
   Согласование FILES|1, FILE_OFFER/FILE_UPLOAD/FILE_RESULT: валидация,
   гейт по filesOn, ранний отказ по номеру FILE_SEND и отзыв предложения. */

static void test_files(AmityState *s)
{
    const char *tok = "0123456789abcdef0123456789abcdef";       /* 32 hex */
    const char *sha = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    int rc;
    char line[256];

    fresh(s);

    /* без FILES|1 команды передачи мимо */
    sprintf(line, "FILE_OFFER|%s|file|1024|%s|report.txt", tok, sha);
    rc = feed(s, line);
    eq_int(rc, AMITY_LINE_OK, "offer ignored without FILES");
    eq_int(s->offerToken[0], 0, "offer not set without FILES");
    eq_int(proto_take_flags(), 0, "no flags without FILES");

    /* FILES|1 включает передачу */
    rc = feed(s, "FILES|1");
    eq_int(rc, AMITY_LINE_OK, "FILES rc");
    eq_int(s->filesOn, 1, "FILES on");
    eq_int(proto_take_flags() & AMITY_PF_FILES, AMITY_PF_FILES, "FILES event flag");

    /* валидное предложение файла */
    sprintf(line, "FILE_OFFER|%s|file|1024|%s|report.txt", tok, sha);
    rc = feed(s, line);
    eq_int(rc, AMITY_LINE_OK, "offer rc");
    eq_int(s->offerKind, AMITY_OFFER_KIND_FILE, "offer kind file");
    eq_str(s->offerToken, tok, "offer token");
    eq_str(s->offerName, "report.txt", "offer name");
    eq_int((int)s->offerSize, 1024, "offer size");

    /* валидное предложение обновления */
    sprintf(line, "FILE_OFFER|%s|update|2048|%s|AMITYU~1.AMU", tok, sha);
    rc = feed(s, line);
    eq_int(rc, AMITY_LINE_OK, "offer update rc");
    eq_int(s->offerKind, AMITY_OFFER_KIND_UPDATE, "offer kind update");
    eq_str(s->offerName, "AMITYU~1.AMU", "offer update name");

    /* во время работающего сеанса новое предложение не принимается */
    s->ftBusy = 1;
    sprintf(line, "FILE_OFFER|%s|file|1024|%s|other.txt", tok, sha);
    rc = feed(s, line);
    eq_int(rc, AMITY_LINE_OK, "offer ignored while busy");
    eq_str(s->offerName, "AMITYU~1.AMU", "offer kept while busy");
    s->ftBusy = 0;

    /* мусор в полях предложения отклоняется */
    sprintf(line, "FILE_OFFER|zz%s|file|1024|%s|a.txt", tok + 2, sha);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer bad token rc");
    sprintf(line, "FILE_OFFER|%s|file|abc|%s|a.txt", tok, sha);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer bad size rc");
    sprintf(line, "FILE_OFFER|%s|file|1024|xyz|a.txt", tok);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer bad sha rc");
    sprintf(line, "FILE_OFFER|%s|file|1024|%s|a/b.txt", tok, sha);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer path name rc");
    sprintf(line, "FILE_OFFER|%s|zip|1024|%s|a.txt", tok, sha);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer bad kind rc");
    sprintf(line, "FILE_OFFER|%s|update|0|%s|a.AMU", tok, sha);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer empty update rc");
    sprintf(line, "FILE_OFFER|%s|file|%lu|%s|a.txt", tok,
            16UL * 1024UL * 1024UL + 1, sha);
    eq_int(feed(s, line), AMITY_LINE_BAD, "offer too big rc");

    /* FILE_UPLOAD по нашему FILE_SEND: токен принят */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    s->putPending = 1;
    s->putId = 7;
    strcpy(s->putName, "photo.bmp");
    rc = feed(s, "FILE_UPLOAD|7|0123456789abcdef0123456789abcdef");
    eq_int(rc, AMITY_LINE_OK, "upload rc");
    eq_str(s->putToken, tok, "upload token");
    eq_int(proto_take_flags() & AMITY_PF_FT_UPLOAD, AMITY_PF_FT_UPLOAD,
           "upload event flag");

    /* FILE_UPLOAD с чужим id: токен отдаётся для declined */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    s->putPending = 1;
    s->putId = 7;
    rc = feed(s, "FILE_UPLOAD|99|0123456789abcdef0123456789abcdef");
    eq_int(rc, AMITY_LINE_OK, "foreign upload rc");
    eq_str(s->putRejectToken, tok, "foreign upload reject token");
    eq_int(proto_take_flags() & AMITY_PF_FT_REJECT, AMITY_PF_FT_REJECT,
           "reject event flag");

    /* FILE_UPLOAD без ожидающего предложения — тоже REJECT */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    rc = feed(s, "FILE_UPLOAD|1|0123456789abcdef0123456789abcdef");
    eq_int(rc, AMITY_LINE_OK, "upload without pending rc");
    eq_str(s->putRejectToken, tok, "upload without pending reject token");
    eq_int(proto_take_flags() & AMITY_PF_FT_REJECT, AMITY_PF_FT_REJECT,
           "reject flag no pending");

    /* итог отправки по токену после FILE_UPLOAD */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    s->putPending = 1;
    s->putId = 7;
    feed(s, "FILE_UPLOAD|7|0123456789abcdef0123456789abcdef");
    proto_take_flags();
    rc = feed(s, "FILE_RESULT|0123456789abcdef0123456789abcdef|ok|all good");
    eq_int(rc, AMITY_LINE_OK, "result ok rc");
    eq_int(s->putResult, 0, "result ok value");
    eq_int(s->putDone, 1, "result ok done");
    eq_str(s->putResultText, "all good", "result ok text");
    eq_int(proto_take_flags() & AMITY_PF_FT_RESULT, AMITY_PF_FT_RESULT,
           "result event flag");

    /* ранний отказ хоста: FILE_RESULT с номером FILE_SEND, токена нет */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    s->putPending = 1;
    s->putId = 7;
    rc = feed(s, "FILE_RESULT|7|declined|too large");
    eq_int(rc, AMITY_LINE_OK, "early decline rc");
    eq_int(s->putResult, 2, "early decline value");
    eq_int(s->putDone, 1, "early decline done");
    eq_int(proto_take_flags() & AMITY_PF_FT_RESULT, AMITY_PF_FT_RESULT,
           "early decline flag");

    /* чужой номер итога не трогает наше ожидание */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    s->putPending = 1;
    s->putId = 7;
    feed(s, "FILE_RESULT|8|declined|other");
    eq_int(s->putResult, -1, "foreign id ignored");
    eq_int(s->putDone, 0, "foreign id no done");
    eq_int(proto_take_flags(), 0, "foreign id no flags");

    /* отзыв входящего предложения: FILE_RESULT с токеном FILE_OFFER */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    sprintf(line, "FILE_OFFER|%s|file|1024|%s|report.txt", tok, sha);
    feed(s, line);
    proto_take_flags();
    rc = feed(s, "FILE_RESULT|0123456789abcdef0123456789abcdef|declined|revoked");
    eq_int(rc, AMITY_LINE_OK, "offer revoke rc");
    eq_int(s->offerToken[0], 0, "offer cleared by revoke");
    eq_int(s->offerKind, AMITY_OFFER_KIND_FILE, "offer kind reset by revoke");
    eq_int(proto_take_flags() & AMITY_PF_FT_OFFER_GONE, AMITY_PF_FT_OFFER_GONE,
           "revoke event flag");

    /* отзыв предложения не трогает независимую отправку */
    fresh(s);
    feed(s, "FILES|1");
    proto_take_flags();
    sprintf(line, "FILE_OFFER|%s|file|1024|%s|report.txt", tok, sha);
    feed(s, line);
    proto_take_flags();
    s->putPending = 1;
    s->putId = 7;
    rc = feed(s, "FILE_RESULT|0123456789abcdef0123456789abcdef|declined|revoked");
    eq_int(rc, AMITY_LINE_OK, "revoke rc with pending put");
    eq_int(s->offerToken[0], 0, "offer cleared, put untouched");
    eq_int(s->putPending, 1, "put pending untouched");
    eq_int(s->putResult, -1, "put result untouched");
    eq_int(proto_take_flags() & AMITY_PF_FT_OFFER_GONE, AMITY_PF_FT_OFFER_GONE,
           "revoke flag with pending put");

    /* сброс сессии выключает передачу и забывает состояние файлов */
    proto_reset(s);
    eq_int(s->filesOn, 0, "reset clears FILES");
    eq_int(s->putDone, 0, "reset clears putDone");
    eq_int(s->putRejectToken[0], 0, "reset clears reject token");
}

/* ---------- дата ---------- */

static void test_dates(void)
{
    int y, m, d, hh, mi, ss;
    long z;
    __int64 secs;

    z = amity_days_from_civil(2026, 12, 1);
    eq_int((int)(z - amity_days_from_civil(2026, 11, 30)), 1, "civil days consecutive");

    amity_civil_from_days(z, &y, &m, &d);
    eq_int(y, 2026, "civil year");
    eq_int(m, 12, "civil month");
    eq_int(d, 1, "civil day");

    secs = amity_make_seconds(2026, 12, 1, 7, 30, 0);
    amity_split_seconds(secs, &y, &m, &d, &hh, &mi, &ss);
    eq_int(y, 2026, "split year");
    eq_int(m, 12, "split month");
    eq_int(d, 1, "split day");
    eq_int(hh, 7, "split hour");
    eq_int(mi, 30, "split minute");
    eq_int(ss, 0, "split second");
}

/* ---------- main ---------- */

int main(void)
{
    AmityState st;

    printf("AmityLink proto test: protocol v%d, client %d\n",
           AMITY_PROTOCOL_VERSION, AMITY_CLIENT_VERSION);

    test_time(&st);
    test_pong(&st);
    test_clock_lock(&st);
    test_pre_time_alarm_pong(&st);
    test_diag(&st);
    test_alarm(&st);
    test_calendar(&st);
    test_calendar_pipe(&st);
    test_macros(&st);
    test_macro_result(&st);
    test_welcome(&st);
    test_ping(&st);
    test_feature(&st);
    test_wx(&st);
    test_news(&st);
    test_playback(&st);
    test_cal_events(&st);
    test_note_result(&st);
    test_files(&st);
    test_errors(&st);
    test_dates();

    printf("proto_test: %d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
