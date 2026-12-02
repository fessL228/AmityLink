#ifndef AMITY_RENDER_H
#define AMITY_RENDER_H

/* Общий рендерер экрана AmityLink. Один и тот же код рисует экран на
   планшете под Windows 95 и в тестовом просмотрщике под Windows 11,
   поэтому вся геометрия проверяется без запуска эмулятора. */

#include <windows.h>

#define AMITY_W 640
#define AMITY_H 480

#define AMITY_PAGE_HOME 0
#define AMITY_PAGE_NEWS 1
#define AMITY_PAGE_SYSTEM 2
#define AMITY_PAGE_CALENDAR 3
#define AMITY_PAGE_NOTES 4
#define AMITY_PAGE_FILES 5     /* передача файлов и обновлений (хост v103) */

/* Вид входящего предложения FILE_OFFER. Числа совпадают с
   AMITY_FT_KIND_FILE / AMITY_FT_KIND_UPDATE ядра передачи. */
#define AMITY_OFFER_KIND_FILE   0
#define AMITY_OFFER_KIND_UPDATE 1

/* Состояние ядра передачи на экране: значения совпадают с AMITY_FT_STATE_*
   из file_transfer.h.  main.cpp копирует ft_state() в AmityState.ftState;
   render.cpp не линкует ядро и пользуется только этими зеркалами. */
#define AMITY_FT_UI_IDLE   0
#define AMITY_FT_UI_GET    1
#define AMITY_FT_UI_PUT    2
#define AMITY_FT_UI_DONE   3
#define AMITY_FT_UI_ERROR  4

#define AMITY_MAX_CAL 48          /* маркеры занятых дней (CAL_DAY) */
#define AMITY_MAX_NEWS 12
#define AMITY_MAX_MACROS 6
#define AMITY_MAX_CAL_EVENTS 8    /* событий одного дня на страницу */

#define AMITY_ACT_NONE 0
#define AMITY_ACT_NAV_FIRST 100
#define AMITY_ACT_ALARM_STOP 200
#define AMITY_ACT_ALARM_SNOOZE 201
#define AMITY_ACT_CAL_PREV 300
#define AMITY_ACT_CAL_NEXT 301
#define AMITY_ACT_PING 400
#define AMITY_ACT_MACRO_FIRST 500
#define AMITY_ACT_CAL_DAY_FIRST 600
#define AMITY_ACT_NOTES 700       /* кнопка «Заметки» на баннере */
#define AMITY_ACT_NOTE_CANVAS 710 /* попадание внутрь холста заметок */
#define AMITY_ACT_NOTE_CLEAR 711
#define AMITY_ACT_NOTE_SEND 712
#define AMITY_ACT_NOTE_BACK 713
#define AMITY_ACT_NOW_PREV 720
#define AMITY_ACT_NOW_TOGGLE 721
#define AMITY_ACT_NOW_NEXT 722
#define AMITY_ACT_NOW_SEEK 723    /* перетаскивание/тап по полосе перемотки */
#define AMITY_ACT_CAL_EV_PREV 730 /* страница событий выбранного дня назад */
#define AMITY_ACT_CAL_EV_NEXT 731
#define AMITY_ACT_AUTOSTART    742 /* тумблер автозагрузки на странице «Система» */
#define AMITY_ACT_LANG_TOGGLE  743 /* язык интерфейса: русский / English (Система) */
#define AMITY_ACT_THEME_TOGGLE 744 /* тема: светлая / тёмная (Система) */

/* Страница «Файлы» (хост v103): отдельная кнопка на баннере, четыре вкладки
   навигации не трогаются. */
#define AMITY_ACT_FILES         800 /* кнопка «Файлы» на баннере */
#define AMITY_ACT_FILES_ACCEPT  801 /* принять входящий файл/обновление */
#define AMITY_ACT_FILES_DECLINE 802 /* отказаться от входящего файла */
#define AMITY_ACT_FILES_CANCEL  803 /* прервать текущую передачу (можно позже) */
#define AMITY_ACT_FILES_RETRY   804 /* после ошибки: продолжить с проверенного места */
#define AMITY_ACT_FILES_UPLOAD  805 /* выбрать файл для отправки на ПК */
#define AMITY_ACT_FILES_INSTALL 806 /* установить скачанный UPDATE.PKG */
#define AMITY_ACT_FILES_ROLLBACK 807 /* откат к прежнему рабочему клиенту */
#define AMITY_ACT_FILES_BACK    808 /* назад к прежней странице */

/* Геометрия полосы перемотки на главной (панель «Сейчас играет»).  Тот же
   модуль рисует её в render.cpp и считает позицию тапа в main.cpp, поэтому
   числа вынесены сюда. */
#define AMITY_NOW_BAR_X 258
#define AMITY_NOW_BAR_Y 362
#define AMITY_NOW_BAR_W 156
#define AMITY_NOW_BAR_H 10

typedef struct {
    int year, month, day;
    char text[72];              /* CP1251 */
} AmityCalItem;

typedef struct {
    char title[96];             /* CP1251 */
    char source[32];            /* CP1251 */
    char when[8];
} AmityNewsItem;

typedef struct {
    int id;
    char label[28];             /* CP1251 */
    int icon;
} AmityMacro;

typedef struct {
    int page;
    int connected;
    int searching;
    int syncTime;
    __int64 localSeconds;       /* локальное время, секунды с 1970 */
    int utcOffsetMin;

    int alarmEnabled;
    int alarmHour, alarmMin;
    int alarmRinging;
    int alarmDateY, alarmDateM, alarmDateD;

    int calYear, calMonth, calLoading, calCount;
    int calSelectedDay;
    AmityCalItem cal[AMITY_MAX_CAL];

    /* Расширенный календарь (хост v102): события выбранного дня страницами.
       cal[] остаётся источником маркеров занятых дней. */
    int calEventsYear, calEventsMonth, calEventsDay;
    int calEventsOffset, calEventsTotal, calEventsCount;
    int calEventsLoading;
    char calEvents[AMITY_MAX_CAL_EVENTS][72];   /* CP1251 */

    int newsCount;
    AmityNewsItem news[AMITY_MAX_NEWS];

    int macroCount;
    AmityMacro macros[AMITY_MAX_MACROS];
    int macroResult;            /* -1 нет, 0 ок, 1 ошибка */
    int macroResultId;
    unsigned long macroResultTick;

    int weatherValid;
    char weatherTemp[12];
    char weatherText[48];       /* CP1251 */

    /* PLAYBACK (хост v102): generation — номер состояния трека; все
       команды PLAYER уходят с тем же generation, чтобы хост отбрасывал
       устаревшие. */
    int trackValid;
    int trackPlaying;
    int trackPosSec, trackLenSec;
    int trackSeekable;
    unsigned long trackGen;
    char track[96];             /* CP1251 */

    /* Протокольные расширения включены: хост ответил FEATURE|1. */
    int featureOn;

    /* NOTE_RESULT: подтверждение отправленной заметки. */
    int noteResult;             /* -1 нет, 0 ок, 1 ошибка */
    int noteResultId;
    char noteResultText[64];    /* CP1251 */
    int noteSending;            /* заметка уходит кусками в этот момент */
    unsigned long noteSavedTick; /* GetTickCount последнего локального сохранения */

    /* Автозагрузка (HKCU\...\Run): фактическое состояние, обновляется при
       входе на страницу «Система» и после нажатия тумблера. */
    int autostartOn;

    /* Язык интерфейса (0 — русский, 1 — English) и тема (0 — светлая,
       1 — тёмная).  Приходят из [ui] amity.ini, переключаются тумблерами
       на странице «Система» и сохраняются туда же (store_load_ui /
       store_save_ui).  Значения по умолчанию: русский, светлая. */
    int lang;
    int theme;

    /* ---------- передача файлов и обновлений (хост v103) ----------
       Сама передача живёт в ядре file_transfer.cpp (один сеанс за раз);
       сюда main.cpp копирует только то, что нужно рисовать.  Значения
       ftState совпадают с AMITY_FT_STATE_* ядра (зеркало AMITY_FT_UI_*). */
    int filesOn;                    /* FILES|1 получен: передача доступна */
    int offerKind;                  /* AMITY_OFFER_KIND_FILE / _UPDATE */
    char offerToken[40];            /* токен входящего предложения (32 hex) */
    char offerName[64];             /* имя без пути */
    unsigned long offerSize;
    char offerSha[72];              /* 64 hex */

    /* Исходящее предложение FILE_SEND: ждём FILE_UPLOAD от хоста. */
    int putPending;
    int putId;
    char putPath[MAX_PATH];         /* полный путь отправляемого файла */
    char putName[64];               /* имя в строке FILE_SEND (без пути) */
    unsigned long putSize;
    char putSha[72];
    char putToken[40];              /* токен из FILE_UPLOAD */
    char putRejectToken[40];        /* чужой FILE_UPLOAD: токен для FILE_RESULT|declined */
    int putResult;                  /* -1 нет, 0 ок, 1 ошибка, 2 отказ (хост) */
    int putDone;                    /* хост прислал итог отправки (FILE_RESULT) */
    char putResultText[64];         /* CP1251 */

    /* Позиция ядра передачи, обновляется из ft_tick(). */
    int ftState;                    /* AMITY_FT_UI_* */
    int ftBusy;
    unsigned long ftDone, ftTotal;  /* прогресс (проверка/передача) */
    char ftStatus[40];              /* короткий статус ядра (CP1251) */
    char ftError[64];               /* текст ошибки (CP1251) */
    char ftResultPath[MAX_PATH];    /* куда опубликован принятый файл */

    /* Обновление клиента. */
    int updVersion;                 /* версия UPDATE.PKG (0 — неизвестна) */
    int updReady;                   /* UPDATE.PKG получен и проверен */
    int updRollback;                /* запущены загрузчиком: откат доступен */

    char hostName[32];
    char hostAddr[24];
    char localAddr[24];
    char lastError[64];         /* CP1251 */
    int clientVersion;
    unsigned long uptimeSec;

    /* показатели обмена для страницы «Система» */
    int latencyMs;              /* отклик на PING */
    int packetsIn, packetsOut;
    unsigned long lastSyncSec;  /* возраст синхронизации часов, сек; «никогда»
                                   на экране различается флагом syncTime */
} AmityState;

void amity_init(HDC refDc);
void amity_shutdown(void);
void amity_render(HDC targetDc, AmityState *s);
int amity_hit_test(AmityState *s, int x, int y);

#ifdef AMITY_DEBUG
/* Контрольный лист цифр: нужен тестовому просмотрщику, чтобы проверять
   форму глифов отдельно от карточки часов. */
void amity_debug_glyphs(HDC targetDc);
#endif

#endif
