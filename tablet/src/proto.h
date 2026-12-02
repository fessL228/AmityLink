#ifndef AMITY_PROTO_H
#define AMITY_PROTO_H

/* Разбор строк протокола AmityLink v1 (docs/protocol.md).
   Модуль не работает с сетью и файлами: proto_handle_line только правит
   AmityState, поэтому его можно проверять отдельным тестом на ПК
   (tools/proto_test). */

#include "render.h"

#define AMITY_PROTOCOL_VERSION 1
#define AMITY_CLIENT_VERSION   105

/* Расширения v102: WX, NEWS_*, PLAYBACK/PLAYER, NOTE_*, CAL_EVENTS_* и
   согласование FEATURE|1.  Клиент остаётся совместимым с хостами v101:
   новые команды приходят только после ответа хоста на FEATURE|1, а старые
   хосты его просто не знают.
   v103: передача файлов и обновлений (FILES|1, FILE_OFFER/SEND/UPLOAD/
   RESULT) — то же согласование: поддержка узнаётся только из FILES|1,
   обрыв соединения сбрасывает признак (filesOn).
   v105: детальные страницы (DETAILS|1, WX_DETAIL_*, NEWS_REF, NEWS_TEXT_*,
   ALARM_SET/ALARM_SET_ACK).  Клиент шлёт DETAILS|1 после WELCOME; хост
   отвечает DETAILS|1 только клиентам >= 105, и только тогда клиент считает
   детальные страницы включёнными (detailsOn).  Будильник редактируется и
   локально (escrow в amity.ini), ALARM_SET уходит один раз за отправку и
   не дублируется, пока ALARM_SET_ACK на него не пришёл (alarmInFlight);
   до ACK на текущие значения или переподключения входящие ALARM/TIME
   настройки будильника не применяются, чтобы свежий snapshot не затирал
   правку. */

#define AMITY_MAX_LINE  512   /* предел длины строки протокола без перевода строки */
#define AMITY_MAX_FIELD 128   /* предел длины одного поля */

/* коды возврата proto_handle_line */
#define AMITY_LINE_OK           0
#define AMITY_LINE_EMPTY      (-1)   /* пустая строка, состояние не менялось */
#define AMITY_LINE_UNKNOWN    (-2)   /* неизвестная команда */
#define AMITY_LINE_BAD        (-3)   /* неверный формат или число */
#define AMITY_LINE_FIELD_LONG (-4)   /* строка или поле длиннее лимита */

/* флаги побочных эффектов, накопленные при разборе; снимаются proto_take_flags */
#define AMITY_PF_SAVE_ALARM 0x01   /* будильник изменился: обновить amity.ini */
#define AMITY_PF_WELCOME    0x02   /* пришёл WELCOME */
#define AMITY_PF_TIME       0x04   /* пришло TIME */
#define AMITY_PF_PING       0x08   /* пришёл PING: ответить PONG */
#define AMITY_PF_FEATURE    0x10   /* пришёл FEATURE|1: расширения включены */
#define AMITY_PF_FILES      0x20   /* пришёл FILES|1: передача файлов доступна */
#define AMITY_PF_FT_UPLOAD  0x40   /* пришёл FILE_UPLOAD: можно ft_start_put */
#define AMITY_PF_FT_RESULT  0x80   /* пришёл FILE_RESULT: исход отправки известен */
#define AMITY_PF_FT_REJECT  0x100  /* FILE_UPLOAD без нашего предложения: ответить declined */
#define AMITY_PF_FT_OFFER_GONE 0x200 /* FILE_RESULT с токеном FILE_OFFER: предложение отозвано */
#define AMITY_PF_DETAILS   0x400  /* пришёл DETAILS|1: детальные страницы включены */
#define AMITY_PF_WX_DETAIL 0x800  /* пришёл WX_DETAIL_END: слоты прогноза обновлены */
#define AMITY_PF_NEWS_TEXT 0x1000 /* пришёл NEWS_TEXT_END: текст новости обновлён */
#define AMITY_PF_ALARM_ACK 0x2000 /* пришёл ALARM_SET_ACK: итог отправки будильника */

int  proto_handle_line(AmityState *s, const char *line);
int  proto_take_flags(void);
void proto_reset(AmityState *s);
long proto_take_ping_tick(void);

/* Клиент сообщает номер отправленного PING, чтобы посчитать задержку по
   PONG с тем же номером (AmityState.latencyMs). */
void proto_note_ping_send(long seq);

/* Новая сессия: отменить ожидание PONG, чтобы ответ со старого
   соединения не сошёлся с новым номером PING. */
void proto_reset_ping(void);

/* Часы: TIME и PONG дают точку отсчёта, между ними время идёт по
   GetTickCount. Сеть для этого не нужна. */
void    proto_clock_set(__int64 epochUtc, int utcOffsetMin);
__int64 proto_clock_now(void);
int     proto_clock_synced(void);

/* Точный возраст последней синхронизации часов: секунды от точки
   TIME/ALARM/PONG, считанные по tick часов. -1 — синхронизации ещё не было. */
long    proto_sync_age_sec(void);

/* Гражданская дата и секунды от 1970-01-01 (всегда локальные секунды). */
long    amity_days_from_civil(int y, int m, int d);
void    amity_civil_from_days(long z, int *y, int *m, int *d);
void    amity_split_seconds(__int64 secs, int *y, int *m, int *d,
                            int *hh, int *mi, int *ss);
__int64 amity_make_seconds(int y, int m, int d, int hh, int mi, int ss);

#endif
