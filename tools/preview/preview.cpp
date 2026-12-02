/* Тестовый просмотрщик экрана AmityLink.

   Собирает tablet/src/render.cpp под Windows x64/x86, рисует несколько
   состояний интерфейса и сохраняет их кадры в BMP. Так вёрстка проверяется
   попиксельно без запуска эмулятора Windows 95 и без планшета. */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "render.h"
#include "notes.h"

#define SHOT_W AMITY_W
#define SHOT_H AMITY_H

static HBITMAP gBmp;
static HDC gDc;
static HDC gRef;
static unsigned char *gBits;

/* Тестовые данные в CP1251 (в исходнике показаны как escape-байты). */
static const char *ev1 = "\xc2\xf1\xf2\xf0\xe5\xf7\xe0\x20\xf1\x20\xea\xee\xec\xe0\xed\xe4\xee\xe9";       /* Встреча с командой */
static const char *ev2 = "\xce\xe1\xed\xee\xe2\xe8\xf2\xfc\x20\xf1\xe1\xee\xf0\xea\xf3";                   /* Обновить сборку */
static const char *ev3 = "\xc4\xe5\xed\xfc\x20\xf0\xee\xe6\xe4\xe5\xed\xe8\xff";                           /* День рождения */
static const char *ev4 = "\xca\xf3\xef\xe8\xf2\xfc\x20\xea\xe0\xf0\xf2\xf0\xe8\xe4\xe6";                   /* Купить картридж */
static const char *ev5 = "\xcf\xeb\xe0\xed\xb8\xf0\xea\xe0\x20\xe2\x20\x31\x30\x3a\x30\x30";               /* Планёрка в 10:00 */

/* Передача файлов (хост v103): валидный токен и SHA-256 для карточки. */
static const char *ftTok32 = "0123456789abcdef0123456789abcdef";
static const char *ftSha64 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static const char *nw1 = "\xce\xe1\xe7\xee\xf0\x20\x41\x6d\x35\x78\x38\x36\x20\xe2\x20\x32\x30\x32\x36";   /* Обзор Am5x86 в 2026 */
static const char *nw2 = "\xca\xe0\xea\x20\xf1\xee\xe1\xf0\xe0\xf2\xfc\x20\x41\x75\x64\x69\x6f\x20\x50\x43"; /* Как собрать Audio PC */
static const char *nw3 = "\xcf\xee\xe4\xea\xe0\xf1\xf2\x20\xee\x20\xf0\xe5\xf2\xf0\xee\x2d\xe8\xe3\xf0\xe0\xf5"; /* Подкаст о ретро-играх */
static const char *nw4 = "\x57\x69\x6e\x64\x6f\x77\x73\x20\x39\x35\x20\xe2\x20\x38\x36\x42\x6f\x78";       /* Windows 95 в 86Box */
static const char *nw5 = "\xca\xe0\xf0\xf2\xf0\xe8\xe4\xe6\xe8\x20\xe8\x20\xe7\xe2\xf3\xea\x20\x41\x64\x4c\x69\x62"; /* Картриджи и звук AdLib */
static const char *nw6 = "\xc2\xfb\xf1\xf2\xe0\xe2\xea\xe0\x20\xf0\xe5\xf2\xf0\xee\xf2\xe5\xf5\xed\xe8\xea\xe8"; /* Выставка ретротехники */
static const char *wx1 = "\xd1\xee\xeb\xed\xe5\xf7\xed\xee";                                               /* Солнечно */
static const char *tr1 = "\x44\x65\x65\x70\x20\x50\x75\x72\x70\x6c\x65\x20\x2d\x20\x43\x68\x69\x6c\x64\x20\x69\x6e\x20\x54\x69\x6d\x65";

/* 2026-12-01 09:41:00 по Гринвичу + 3 часа = 12:41 локально */
static __int64 stamp(int y, int mo, int d, int h, int mi)
{
    /* дни от 1970-01-01 (алгоритм Говарда Хиннанта) */
    long yy = y - (mo <= 2 ? 1 : 0);
    long era = (yy >= 0 ? yy : yy - 399) / 400;
    long yoe = yy - era * 400;
    long mm = mo + (mo > 2 ? -3 : 9);
    long doy = (153 * mm + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    return ((__int64)days * 86400) + h * 3600 + mi * 60;
}

static void setstr(char *dst, int cap, const char *src)
{
    if (cap <= 0) return;
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = 0;
}

static void fill_base(AmityState *s)
{
    memset(s, 0, sizeof(*s));
    s->page = AMITY_PAGE_HOME;
    s->connected = 1;
    s->syncTime = 1;
    s->localSeconds = stamp(2026, 12, 1, 12, 41);
    s->utcOffsetMin = 180;
    s->alarmEnabled = 1;
    s->alarmHour = 7;
    s->alarmMin = 30;
    s->calYear = 2026;
    s->calMonth = 12;
    s->calSelectedDay = 1;
    s->macroCount = 6;
    {
        int i;
        const char *labels[6] = { "FL Studio", "\xc1\xf0\xe0\xf3\xe7\xe5\xf0", "\xcc\xf3\xe7\xfb\xea\xe0",
                                  "\xd2\xe5\xf0\xec\xe8\xed\xe0\xeb", "\xd1\xe2\xe5\xf2", "\xc1\xeb\xee\xea" };
        for (i = 0; i < 6; i++) {
            s->macros[i].id = 10 + i;
            s->macros[i].icon = i;
            setstr(s->macros[i].label, sizeof(s->macros[i].label), labels[i]);
        }
    }
    s->macroResult = -1;
    s->featureOn = 1;               /* хост v102: расширения согласованы */
    s->autostartOn = 1;             /* автозагрузка включена (страница «Система») */
    s->lang = 0;                    /* русский */
    s->theme = 0;                   /* светлая */
    s->weatherValid = 1;
    setstr(s->weatherTemp, sizeof(s->weatherTemp), "+21");
    setstr(s->weatherText, sizeof(s->weatherText), wx1);
    s->trackValid = 1;
    s->trackPlaying = 1;
    s->trackPosSec = 68;
    s->trackLenSec = 252;
    s->trackSeekable = 1;           /* хост v102: перемотка доступна */
    s->trackGen = 42;
    setstr(s->track, sizeof(s->track), tr1);
    setstr(s->hostName, sizeof(s->hostName), "DESKTOP-AMITY");
    setstr(s->hostAddr, sizeof(s->hostAddr), "192.0.2.10");
    setstr(s->localAddr, sizeof(s->localAddr), "192.168.1.140");
    s->clientVersion = 102;
    s->uptimeSec = 4210;
    s->latencyMs = 12;
    s->packetsIn = 148;
    s->packetsOut = 96;
    s->lastSyncSec = 4;
    s->lastError[0] = 0;
}

static void fill_calendar(AmityState *s)
{
    int i;
    AmityCalItem *c;
    s->calCount = 7;
    for (i = 0; i < s->calCount; i++) {
        s->cal[i].year = 2026;
        s->cal[i].month = 12;
    }
    c = &s->cal[0]; c->day = 1;  setstr(c->text, sizeof(c->text), ev1);
    c = &s->cal[1]; c->day = 3;  setstr(c->text, sizeof(c->text), ev2);
    c = &s->cal[2]; c->day = 8;  setstr(c->text, sizeof(c->text), ev5);
    c = &s->cal[3]; c->day = 15; setstr(c->text, sizeof(c->text), ev4);
    c = &s->cal[4]; c->day = 22; setstr(c->text, sizeof(c->text), ev3);
    c = &s->cal[5]; c->day = 28; setstr(c->text, sizeof(c->text), ev2);
    c = &s->cal[6]; c->day = 31; setstr(c->text, sizeof(c->text), ev1);
}

/* События выбранного дня (хост v102): кадр preview_events показывает список
   с листанием страниц; preview_calendar без них остаётся на v101-фолбэке. */
static void fill_day_events(AmityState *s)
{
    s->calEventsYear = 2026;
    s->calEventsMonth = 12;
    s->calEventsDay = s->calSelectedDay;
    s->calEventsOffset = 0;
    s->calEventsTotal = 3;
    s->calEventsCount = 3;
    setstr(s->calEvents[0], sizeof(s->calEvents[0]), ev1);
    setstr(s->calEvents[1], sizeof(s->calEvents[1]), ev2);
    setstr(s->calEvents[2], sizeof(s->calEvents[2]), ev5);
}

static void fill_news(AmityState *s)
{
    int i;
    /* Шесть разных строк: видно и перенос по ширине, и разную длину названий. */
    const char *titles[6] = { nw1, nw2, nw3, nw4, nw5, nw6 };
    const char *sources[6] = { "Habr", "3DNews", "Podcast", "iXBT", "Habr", "Lenta" };
    const char *whens[6] = { "09:20", "08:05", "07:40",
                             "\xe2\xf7\xe5\xf0\xe0",        /* вчера */
                             "\xe2\xf7\xe5\xf0\xe0",        /* вчера */
                             "\x32\x20\xe4\xed\xff" };      /* 2 дня */
    s->newsCount = 6;
    for (i = 0; i < s->newsCount; i++) {
        setstr(s->news[i].title, sizeof(s->news[i].title), titles[i]);
        setstr(s->news[i].source, sizeof(s->news[i].source), sources[i]);
        setstr(s->news[i].when, sizeof(s->news[i].when), whens[i]);
    }
}

/* Детальные страницы (хост v105): прогноз по часам — 8 слотов (2 дня x 4
   часа), раскладка по позиции day*4+hour/6, как у парсера. */
static void fill_wx_detail(AmityState *s)
{
    static const struct { int day, hour, temp, wmo; } slots[8] = {
        { 0, 0, -2, 0 },   /* сегодня 00:00, ясно */
        { 0, 6, 1, 3 },    /* 06:00, пасмурно */
        { 0, 12, 6, 2 },   /* 12:00, переменная облачность */
        { 0, 18, 3, 51 },  /* 18:00, морось */
        { 1, 0, -4, 1 },   /* завтра 00:00, преимущественно ясно */
        { 1, 6, 0, 61 },   /* 06:00, дождь */
        { 1, 12, 5, 71 },  /* 12:00, снег */
        { 1, 18, 1, 95 }   /* 18:00, гроза */
    };
    int i;
    s->detailsOn = 1;
    s->wxDetailValid = 1;
    s->wxDetailLoading = 0;
    for (i = 0; i < 8; i++) {
        s->wxSlots[i].valid = 1;
        s->wxSlots[i].day = slots[i].day;
        s->wxSlots[i].hour = slots[i].hour;
        s->wxSlots[i].tempC = slots[i].temp;
        s->wxSlots[i].wmo = slots[i].wmo;
    }
}

static const char *rdr1 = "\xca\xee\xec\xef\xe0\xed\xe8\xff\x20\x41\x6d\x69\x74\x79\x20\xf0\xe0\xf1\xf1\xea\xe0\xe7\xe0\xeb\xe0\x20\xf1\xe2\xee\xe9\x20\xed\xee\xe2\xfb\xe9\x20\xea\xeb\xe8\xe5\xed\xf2\x20\xe4\xeb\xff\x20\x57\x69\x6e\x64\x6f\x77\x73\x20\x39\x35"; /* Компания Amity рассказала о своей новой клиент для Windows 95 */
static const char *rdr2 = "\xcf\xee\xe4\xe4\xe5\xf0\xe6\xea\xe0\x20\xf2\xe5\xf5\xed\xee\xeb\xee\xe3\xe8\xe8\x20\x4d\x41\x58\x20\x28\x35\x38\x36\x29\x2c\x20\xf2\xe0\xea\x20\xf7\xf2\xee\x20\xef\xee\xe7\xe2\xee\xeb\xe8\xf2\x20\xf1\xee\xe2\xf0\xe5\xec\xe5\xed\xed\xfb\xec\x20\xf1\xe8\xf1\xf2\xe5\xec\xe0\xec"; /* Поддержка технологии MAX (586), так что позволяет современным системам */
static const char *rdr3 = "\xca\xeb\xe8\xe5\xed\xf2\x20\xf0\xe0\xe1\xee\xf2\xe0\xe5\xf2\x20\xed\xe0\x20\xef\xeb\xe0\xed\xf8\xe5\xf2\xe5\x20\xf1\x20\xd1\x2d\xea\xee\xed\xf1\xee\xeb\xe5\xec\x20\xe8\x20\xf1\xf2\xe8\xeb\xf3\xf1\xee\xec"; /* Клиент работает на планшете с С-консолью и стилусом */

/* Чтение новости: 3 страницы, полный текст, id строки из ленты. */
static void fill_news_reader(AmityState *s)
{
    int i;
    s->detailsOn = 1;
    s->newsReaderRow = 0;
    setstr(s->newsReaderId, sizeof(s->newsReaderId),
           "00112233445566778899aabbccddeeff");
    s->newsReaderPage = 2;
    s->newsReaderPages = 3;
    s->newsReaderKind = 2;
    s->newsReaderLoading = 0;
    s->newsReaderCount = 3;
    setstr(s->newsReaderLines[0], sizeof(s->newsReaderLines[0]), rdr1);
    setstr(s->newsReaderLines[1], sizeof(s->newsReaderLines[1]), rdr2);
    setstr(s->newsReaderLines[2], sizeof(s->newsReaderLines[2]), rdr3);
    for (i = 3; i < AMITY_MAX_NEWS_TEXT; i++) s->newsReaderLines[i][0] = 0;
}

/* Редактор будильника: правка живёт в alarmEdit*, статус «отправляется». */
static void fill_alarm_edit(AmityState *s)
{
    s->detailsOn = 1;
    s->alarmEditActive = 1;
    s->alarmEditHour = 7;
    s->alarmEditMin = 30;
    s->alarmEditEnabled = 1;
    s->alarmSyncState = 2;              /* «Отправка на ПК…» */
}

static void save_bmp(const char *name)
{
    BITMAPFILEHEADER fh;
    BITMAPINFOHEADER ih;
    FILE *f;
    int y, row = SHOT_W * 4;
    char path[260];
    unsigned char *rowbuf;

    sprintf(path, "%s.bmp", name);
    f = fopen(path, "wb");
    if (!f) { printf("cannot write %s\n", path); return; }

    memset(&fh, 0, sizeof(fh));
    memset(&ih, 0, sizeof(ih));
    ih.biSize = sizeof(ih);
    ih.biWidth = SHOT_W;
    ih.biHeight = SHOT_H;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = row * SHOT_H;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + ih.biSizeImage;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);

    rowbuf = (unsigned char *)malloc(row);
    for (y = SHOT_H - 1; y >= 0; y--) {
        memcpy(rowbuf, gBits + y * row, row);
        fwrite(rowbuf, row, 1, f);
    }
    free(rowbuf);
    fclose(f);
    printf("saved %s\n", path);
}

static void shoot(const char *name, AmityState *s)
{
    amity_render(gDc, s);
    save_bmp(name);
}

int main(void)
{
    AmityState st;
    BITMAPINFO bi;
    int i;

    gRef = CreateCompatibleDC(NULL);
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = SHOT_W;
    bi.bmiHeader.biHeight = -SHOT_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    gBmp = CreateDIBSection(gRef, &bi, DIB_RGB_COLORS, (void **)&gBits, NULL, 0);
    if (!gBmp) { printf("CreateDIBSection failed\n"); return 1; }
    gDc = CreateCompatibleDC(gRef);
    SelectObject(gDc, gBmp);

    amity_init(gRef);

    fill_base(&st);
    shoot("preview_home", &st);

    /* язык и тема на главной: свежие кадры для ревью (ру/светлая — выше) */
    {
        AmityState v;
        v = st;
        v.lang = 1; v.theme = 0; shoot("preview_home_en", &v);
        v = st;
        v.lang = 0; v.theme = 1; shoot("preview_home_dark", &v);
        v = st;
        v.lang = 1; v.theme = 1; shoot("preview_home_en_dark", &v);
    }

    st.page = AMITY_PAGE_CALENDAR;
    fill_calendar(&st);
    shoot("preview_calendar", &st);

    st.page = AMITY_PAGE_NEWS;
    fill_news(&st);
    shoot("preview_news", &st);

    /* детальные страницы (хост v105): прогноз по часам, чтение новости,
       редактор будильника */
    {
        AmityState v;
        v = st;
        v.page = AMITY_PAGE_WX_DETAIL;
        fill_wx_detail(&v);
        shoot("preview_wx_detail", &v);
        v = st;
        v.page = AMITY_PAGE_WX_DETAIL;
        v.detailsOn = 1;
        v.wxDetailValid = 0;
        v.wxDetailLoading = 1;
        shoot("preview_wx_loading", &v);
        v = st;
        v.page = AMITY_PAGE_NEWS_READER;
        fill_news_reader(&v);
        shoot("preview_news_reader", &v);
        /* лента обновилась под читателем: заголовок из копии, строки списка
           больше нет — кадр проверяет, что читатель не потерял статью */
        v = st;
        v.page = AMITY_PAGE_NEWS_READER;
        fill_news_reader(&v);
        setstr(v.newsReaderTitle, sizeof(v.newsReaderTitle),
               "\xd7\xe5\xf2\xe2\xe5\xf0\xf2\xe0\xff \xed\xee\xe2\xee\xf1\xf2\xfc");
        v.newsCount = 0;
        v.newsReaderRow = -1;
        shoot("preview_news_reader_title", &v);
        v = st;
        v.page = AMITY_PAGE_NEWS_READER;
        v.detailsOn = 1;
        v.newsReaderLoading = 1;
        v.newsReaderPages = 0;
        v.newsReaderCount = 0;
        shoot("preview_news_loading", &v);
        v = st;
        v.page = AMITY_PAGE_ALARM_EDIT;
        fill_alarm_edit(&v);
        shoot("preview_alarm_edit", &v);
        v = st;
        v.page = AMITY_PAGE_ALARM_EDIT;
        fill_alarm_edit(&v);
        v.lang = 1;
        shoot("preview_alarm_edit_en", &v);
    }

    st.page = AMITY_PAGE_SYSTEM;
    shoot("preview_system", &st);

    /* язык и тема на «Системе»: ру/светлая — выше, здесь English и тёмная */
    {
        AmityState v;
        v = st;
        v.lang = 1; v.theme = 0; shoot("preview_system_en", &v);
        v = st;
        v.lang = 0; v.theme = 1; shoot("preview_system_dark", &v);
        v = st;
        v.lang = 1; v.theme = 1; shoot("preview_system_en_dark", &v);
    }

    /* события выбранного дня (хост v102) */
    st.page = AMITY_PAGE_CALENDAR;
    fill_calendar(&st);
    fill_day_events(&st);
    shoot("preview_events", &st);

    /* заметки: холст со штрихами стилуса */
    st.page = AMITY_PAGE_NOTES;
    notes_line(40, 40, 210, 150, 1);
    notes_line(210, 150, 60, 175, 1);
    notes_line(60, 175, 230, 55, 1);
    notes_line(120, 25, 120, 180, 1);
    st.noteSavedTick = GetTickCount();
    shoot("preview_notes", &st);
    notes_clear();

    /* страница «Файлы» (хост v103): простой, предложение, приём, ошибка,
       обновление, приём файла, отправка (ожидание/итог), хост без передачи */
    st.page = AMITY_PAGE_FILES;
    st.filesOn = 1;
    shoot("preview_files_idle", &st);

    st.offerKind = AMITY_OFFER_KIND_FILE;
    setstr(st.offerToken, sizeof(st.offerToken), ftTok32);
    setstr(st.offerName, sizeof(st.offerName), "report.txt");
    st.offerSize = 123456;
    setstr(st.offerSha, sizeof(st.offerSha), ftSha64);
    shoot("preview_files_offer", &st);

    st.offerToken[0] = 0;
    setstr(st.offerName, sizeof(st.offerName), "report.bin");
    st.ftBusy = 1;
    st.ftState = AMITY_FT_UI_GET;
    st.ftDone = 262144;
    st.ftTotal = 1048576;
    setstr(st.ftStatus, sizeof(st.ftStatus), "\xef\xf0\xee\xe2\xe5\xf0\xea\xe0");  /* проверка */
    shoot("preview_files_get", &st);

    st.ftBusy = 0;
    st.ftState = AMITY_FT_UI_ERROR;
    st.ftDone = 0;
    st.ftTotal = 0;
    st.ftStatus[0] = 0;
    setstr(st.ftError, sizeof(st.ftError), "\xed\xe5\xf2\x20\xf1\xe2\xff\xe7\xe8");  /* нет связи */
    setstr(st.offerToken, sizeof(st.offerToken), ftTok32);
    setstr(st.offerName, sizeof(st.offerName), "report.bin");
    shoot("preview_files_error", &st);

    st.offerToken[0] = 0;
    st.ftError[0] = 0;
    st.ftState = AMITY_FT_UI_DONE;
    st.offerKind = AMITY_OFFER_KIND_UPDATE;
    st.updReady = 1;
    st.updVersion = 203;
    setstr(st.offerName, sizeof(st.offerName), "AMITYU~1.AMU");
    setstr(st.ftResultPath, sizeof(st.ftResultPath), "C:\\AMITY\\UPDATE.PKG");
    shoot("preview_files_update", &st);

    st.offerKind = AMITY_OFFER_KIND_FILE;
    st.updReady = 0;
    st.updVersion = 0;
    setstr(st.offerName, sizeof(st.offerName), "report.bin");
    setstr(st.ftResultPath, sizeof(st.ftResultPath), "C:\\AMITY\\INBOX\\report.bin");
    shoot("preview_files_done", &st);

    setstr(st.putToken, sizeof(st.putToken), ftTok32);
    setstr(st.putName, sizeof(st.putName), "photo.bmp");
    setstr(st.putPath, sizeof(st.putPath), "C:\\AMITY\\photo.bmp");
    shoot("preview_files_put_wait", &st);

    st.putDone = 1;
    st.putResult = 0;
    st.ftState = AMITY_FT_UI_IDLE;
    shoot("preview_files_put_ok", &st);

    st.putResult = 2;
    setstr(st.putResultText, sizeof(st.putResultText), "\xed\xe5\xf2\x20\xec\xe5\xf1\xf2\xe0");  /* нет места */
    shoot("preview_files_put_declined", &st);

    /* хост без передачи: подсказка */
    st.filesOn = 0;
    st.putDone = 0;
    st.putToken[0] = 0;
    st.putName[0] = 0;
    st.putPath[0] = 0;
    st.putResultText[0] = 0;
    st.ftResultPath[0] = 0;
    st.offerName[0] = 0;
    st.ftState = AMITY_FT_UI_IDLE;
    shoot("preview_files_nosupport", &st);

    /* плеер без перемотки: бегунка на полосе нет, кнопки на месте */
    st.page = AMITY_PAGE_HOME;
    st.trackSeekable = 0;
    shoot("preview_play_noseek", &st);
    st.trackSeekable = 1;

    /* плеер без трека: кнопки управления неактивны (утоплены, иконки
       приглушены) — отдельные кадры для ревью в обеих темах */
    {
        AmityState v;
        st.trackValid = 0;
        st.trackPlaying = 0;
        st.trackPosSec = 0;
        st.trackLenSec = 0;
        v = st;
        v.lang = 0; v.theme = 0; shoot("preview_home_notrack", &v);
        v = st;
        v.lang = 1; v.theme = 1; shoot("preview_home_notrack_en_dark", &v);
        st.trackValid = 1;
        st.trackPlaying = 1;
        st.trackPosSec = 68;
        st.trackLenSec = 252;
    }

    /* автономный режим: связи нет, часы идут от своего таймера */
    st.page = AMITY_PAGE_HOME;
    st.connected = 0;
    st.searching = 1;
    st.syncTime = 0;
    st.weatherValid = 0;
    st.trackValid = 0;
    st.localSeconds = stamp(2026, 12, 1, 12, 44);
    shoot("preview_offline", &st);

    st.searching = 0;
    setstr(st.lastError, sizeof(st.lastError), "\xed\xe5\xf2\x20\xf1\xe2\xff\xe7\xe8");  /* нет связи */

    /* сработавший будильник */
    st.page = AMITY_PAGE_HOME;
    st.connected = 1;
    st.searching = 0;
    st.syncTime = 1;
    st.weatherValid = 1;
    st.trackValid = 1;
    st.localSeconds = stamp(2026, 12, 1, 7, 30);
    st.alarmRinging = 1;
    shoot("preview_alarm", &st);

    /* нажатие макроса: результат виден на кнопке */
    st.alarmRinging = 0;
    st.localSeconds = stamp(2026, 12, 1, 12, 41);
    st.macroResult = 0;
    st.macroResultId = st.macros[0].id;
    shoot("preview_macro_ok", &st);

    /* контрольный лист цифр: формы глифов отдельно от карточки часов */
    amity_debug_glyphs(gDc);
    save_bmp("preview_glyphs");

    /* проверка попадания стилуса */
    {
        struct { int x, y, expect; const char *what; } hits[] = {
            {  84, 440, AMITY_ACT_NAV_FIRST + 0, "nav home" },
            { 241, 440, AMITY_ACT_NAV_FIRST + 1, "nav news" },
            { 398, 440, AMITY_ACT_NAV_FIRST + 2, "nav system" },
            { 555, 440, AMITY_ACT_NAV_FIRST + 3, "nav calendar" },
            {  40, 270, AMITY_ACT_MACRO_FIRST + 0, "macro 1 icon" },
            { 200, 240, AMITY_ACT_MACRO_FIRST + 0, "macro 1 label" },
            { 319, 269, AMITY_ACT_MACRO_FIRST + 1, "macro 2" },
            { 528, 335, AMITY_ACT_MACRO_FIRST + 5, "macro 6" },
            {   9, 239, AMITY_ACT_MACRO_FIRST + 0, "macro 1 corner" },
            { 200,  72, AMITY_ACT_NOTES,            "banner notes button" },
            { 370,  72, AMITY_ACT_FILES,            "banner files button" },
            { 535, 386, AMITY_ACT_NOW_PREV,         "player prev" },
            { 570, 386, AMITY_ACT_NOW_TOGGLE,       "player toggle" },
            { 603, 386, AMITY_ACT_NOW_NEXT,         "player next" },
            { 300, 367, AMITY_ACT_NOW_SEEK,         "player seek bar" },
            { 635, 470, AMITY_ACT_NONE,             "void" },
            { 100, 201, AMITY_ACT_NONE,             "gap above macros" }
        };
        int bad = 0, n = 0;
        for (i = 0; i < (int)(sizeof(hits) / sizeof(hits[0])); i++) {
            int got = amity_hit_test(&st, hits[i].x, hits[i].y);
            n++;
            if (got != hits[i].expect) {
                printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                       hits[i].what, hits[i].x, hits[i].y, got, hits[i].expect);
                bad++;
            }
        }

        /* на плитке без макроса нажатия быть не должно */
        {
            AmityState few = st;
            few.macroCount = 3;
            n++;
            if (amity_hit_test(&few, 528, 335) != AMITY_ACT_NONE) {
                printf("hit test FAIL empty tile is clickable\n");
                bad++;
            }
        }

        /* календарь: стрелки и день */
        {
            AmityState cal = st;
            cal.page = AMITY_PAGE_CALENDAR;
            fill_calendar(&cal);
            fill_day_events(&cal);
            struct { int x, y, expect; const char *what; } chits[] = {
                { 582, 104, AMITY_ACT_CAL_PREV,           "cal prev" },
                { 610, 104, AMITY_ACT_CAL_NEXT,           "cal next" },
                {  24, 154, AMITY_ACT_CAL_DAY_FIRST + 0,  "cal day 1" },
                { 318, 238, AMITY_ACT_CAL_DAY_FIRST + 27, "cal cell row 4 col 7" },
                { 200, 258, AMITY_ACT_CAL_DAY_FIRST + 24, "cal cell row 4 col 4" },
                { 580, 140, AMITY_ACT_CAL_EV_PREV,        "cal events prev" },
                { 608, 140, AMITY_ACT_CAL_EV_NEXT,        "cal events next" }
            };
            for (i = 0; i < (int)(sizeof(chits) / sizeof(chits[0])); i++) {
                int got = amity_hit_test(&cal, chits[i].x, chits[i].y);
                n++;
                if (got != chits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           chits[i].what, chits[i].x, chits[i].y, got, chits[i].expect);
                    bad++;
                }
            }
            /* старый хост (FEATURE не отвечал): стрелки листания событий
               не должны ловить нажатия */
            {
                AmityState old = cal;
                old.featureOn = 0;
                n++;
                if (amity_hit_test(&old, 580, 140) != AMITY_ACT_NONE) {
                    printf("hit test FAIL cal events prev active without features\n");
                    bad++;
                }
            }
            /* на странице календаря плитки макросов не должны ловить нажатия:
               точка над плиткой макроса законно попадает в ячейку сетки, но
               вернуть действие макроса она не имеет права */
            n++;
            {
                int got = amity_hit_test(&cal, 319, 269);
                if (got >= AMITY_ACT_MACRO_FIRST && got < AMITY_ACT_MACRO_FIRST + 6) {
                    printf("hit test FAIL macro %d clickable on calendar page\n",
                           got - AMITY_ACT_MACRO_FIRST);
                    bad++;
                }
            }
        }

        /* система: кнопка проверки связи */
        {
            AmityState sys = st;
            sys.page = AMITY_PAGE_SYSTEM;
            struct { int x, y, expect; const char *what; } shits[] = {
                { 556, 397, AMITY_ACT_PING, "ping button" },
                { 500, 397, AMITY_ACT_PING, "ping left edge" },
                {  30, 298, AMITY_ACT_AUTOSTART, "autostart toggle" },
                { 128, 322, AMITY_ACT_LANG_TOGGLE, "lang toggle" },
                { 128, 346, AMITY_ACT_THEME_TOGGLE, "theme toggle" },
                { 493, 300, AMITY_ACT_NONE, "system body" }
            };
            for (i = 0; i < (int)(sizeof(shits) / sizeof(shits[0])); i++) {
                int got = amity_hit_test(&sys, shits[i].x, shits[i].y);
                n++;
                if (got != shits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           shits[i].what, shits[i].x, shits[i].y, got, shits[i].expect);
                    bad++;
                }
            }
        }

        /* заметки: холст и кнопки */
        {
            AmityState nts = st;
            nts.page = AMITY_PAGE_NOTES;
            struct { int x, y, expect; const char *what; } nhits[] = {
                { 100, 200, AMITY_ACT_NOTE_CANVAS, "notes canvas" },
                { 425, 175, AMITY_ACT_NOTE_CLEAR,  "notes clear" },
                { 425, 215, AMITY_ACT_NOTE_SEND,   "notes send" },
                { 425, 345, AMITY_ACT_NOTE_BACK,   "notes back" },
                {  10, 100, AMITY_ACT_NONE,        "notes panel body" }
            };
            for (i = 0; i < (int)(sizeof(nhits) / sizeof(nhits[0])); i++) {
                int got = amity_hit_test(&nts, nhits[i].x, nhits[i].y);
                n++;
                if (got != nhits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           nhits[i].what, nhits[i].x, nhits[i].y, got, nhits[i].expect);
                    bad++;
                }
            }
        }

        /* файлы: зоны страницы в разных состояниях (хост v103) */
        {
            AmityState fs = st;
            fs.page = AMITY_PAGE_FILES;
            fs.filesOn = 1;
            struct { int x, y, expect; const char *what; } fhits[] = {
                { 250, 345, AMITY_ACT_FILES_UPLOAD,  "files idle upload" },
                { 580, 380, AMITY_ACT_FILES_BACK,    "files back" },
                { 100, 380, AMITY_ACT_NONE,          "files body" },
                { 600, 345, AMITY_ACT_NONE,          "files body right" }
            };
            for (i = 0; i < (int)(sizeof(fhits) / sizeof(fhits[0])); i++) {
                int got = amity_hit_test(&fs, fhits[i].x, fhits[i].y);
                n++;
                if (got != fhits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           fhits[i].what, fhits[i].x, fhits[i].y, got,
                           fhits[i].expect);
                    bad++;
                }
            }

            /* входящее предложение: принять/отклонить */
            {
                AmityState of = fs;
                setstr(of.offerToken, sizeof(of.offerToken), ftTok32);
                of.offerKind = AMITY_OFFER_KIND_FILE;
                struct { int x, y, expect; const char *what; } ohits[] = {
                    { 250, 345, AMITY_ACT_FILES_ACCEPT,   "files accept" },
                    { 380, 345, AMITY_ACT_FILES_DECLINE,  "files decline" }
                };
                for (i = 0; i < (int)(sizeof(ohits) / sizeof(ohits[0])); i++) {
                    int got = amity_hit_test(&of, ohits[i].x, ohits[i].y);
                    n++;
                    if (got != ohits[i].expect) {
                        printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                               ohits[i].what, ohits[i].x, ohits[i].y, got,
                               ohits[i].expect);
                        bad++;
                    }
                }
            }

            /* идёт приём: только прервать */
            {
                AmityState bu = fs;
                bu.ftBusy = 1;
                bu.ftState = AMITY_FT_UI_GET;
                n++;
                if (amity_hit_test(&bu, 320, 345) != AMITY_ACT_FILES_CANCEL) {
                    printf("hit test FAIL files busy cancel\n");
                    bad++;
                }
            }

            /* ошибка с предложением: повторить или отклонить */
            {
                AmityState er = fs;
                er.ftState = AMITY_FT_UI_ERROR;
                setstr(er.offerToken, sizeof(er.offerToken), ftTok32);
                struct { int x, y, expect; const char *what; } ehits[] = {
                    { 250, 345, AMITY_ACT_FILES_RETRY,   "files retry" },
                    { 380, 345, AMITY_ACT_FILES_DECLINE, "files error decline" }
                };
                for (i = 0; i < (int)(sizeof(ehits) / sizeof(ehits[0])); i++) {
                    int got = amity_hit_test(&er, ehits[i].x, ehits[i].y);
                    n++;
                    if (got != ehits[i].expect) {
                        printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                               ehits[i].what, ehits[i].x, ehits[i].y, got,
                               ehits[i].expect);
                        bad++;
                    }
                }
            }

            /* ошибка без предложения: только отмена */
            {
                AmityState er2 = fs;
                er2.ftState = AMITY_FT_UI_ERROR;
                n++;
                if (amity_hit_test(&er2, 320, 345) != AMITY_ACT_FILES_CANCEL) {
                    printf("hit test FAIL files error cancel only\n");
                    bad++;
                }
            }

            /* обновление готово: установить или отправить файл */
            {
                AmityState du = fs;
                du.ftState = AMITY_FT_UI_DONE;
                du.offerKind = AMITY_OFFER_KIND_UPDATE;
                du.updReady = 1;
                struct { int x, y, expect; const char *what; } dhits[] = {
                    { 250, 345, AMITY_ACT_FILES_INSTALL, "files install" },
                    { 380, 345, AMITY_ACT_FILES_UPLOAD,  "files update upload" }
                };
                for (i = 0; i < (int)(sizeof(dhits) / sizeof(dhits[0])); i++) {
                    int got = amity_hit_test(&du, dhits[i].x, dhits[i].y);
                    n++;
                    if (got != dhits[i].expect) {
                        printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                               dhits[i].what, dhits[i].x, dhits[i].y, got,
                               dhits[i].expect);
                        bad++;
                    }
                }
            }

            /* Локальный пакет можно установить до согласования FILES|1. */
            {
                AmityState rd = fs;
                rd.filesOn = 0;
                rd.updReady = 1;
                rd.updVersion = 105;
                struct { int x, y, expect; const char *what; } rdHits[] = {
                    { 250, 345, AMITY_ACT_FILES_INSTALL, "files offline install" },
                    { 380, 345, AMITY_ACT_NONE,          "files offline upload disabled" }
                };
                for (i = 0; i < (int)(sizeof(rdHits) / sizeof(rdHits[0])); i++) {
                    int got = amity_hit_test(&rd, rdHits[i].x, rdHits[i].y);
                    n++;
                    if (got != rdHits[i].expect) {
                        printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                               rdHits[i].what, rdHits[i].x, rdHits[i].y, got,
                               rdHits[i].expect);
                        bad++;
                    }
                }
            }

            /* отправка завершена, ждём ответа ПК: только «Отправить файл» */
            {
                AmityState pw = fs;
                pw.ftState = AMITY_FT_UI_DONE;
                setstr(pw.putToken, sizeof(pw.putToken), ftTok32);
                setstr(pw.putName, sizeof(pw.putName), "photo.bmp");
                n++;
                if (amity_hit_test(&pw, 320, 345) != AMITY_ACT_FILES_UPLOAD) {
                    printf("hit test FAIL files put wait upload\n");
                    bad++;
                }
                n++;
                if (amity_hit_test(&pw, 250, 345) != AMITY_ACT_FILES_UPLOAD) {
                    printf("hit test FAIL files put wait upload left\n");
                    bad++;
                }
            }

            /* итог отправки от ПК: снова «Отправить файл» */
            {
                AmityState pd = fs;
                pd.putDone = 1;
                pd.putResult = 0;
                setstr(pd.putToken, sizeof(pd.putToken), ftTok32);
                n++;
                if (amity_hit_test(&pd, 320, 345) != AMITY_ACT_FILES_UPLOAD) {
                    printf("hit test FAIL files put done upload\n");
                    bad++;
                }
            }
        }

        /* будильник: пока он звенит, доступны только две кнопки */
        {
            AmityState ring = st;
            ring.alarmRinging = 1;
            struct { int x, y, expect; const char *what; } ahits[] = {
                { 235, 290, AMITY_ACT_ALARM_SNOOZE, "alarm snooze" },
                { 405, 290, AMITY_ACT_ALARM_STOP,   "alarm stop" },
                {  84, 440, AMITY_ACT_NONE,         "alarm blocks nav" }
            };
            for (i = 0; i < (int)(sizeof(ahits) / sizeof(ahits[0])); i++) {
                int got = amity_hit_test(&ring, ahits[i].x, ahits[i].y);
                n++;
                if (got != ahits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           ahits[i].what, ahits[i].x, ahits[i].y, got, ahits[i].expect);
                    bad++;
                }
            }
        }

        /* часы: смена секунд не двигает цифры.  Два кадра с разницей в 1 сек
           должны отличаться только в слоте единиц секунд — крайнем правом
           слоте строки HH:MM:SS.  Панель часов (8,92,320,108), строка
           отцентрирована: единицы секунд на x 264..296, y 131..168. */
        {
            AmityState a = st, b;
            unsigned char *prev;
            int cx, cy, px, diff = 0, x0 = -1, y0 = -1, x1 = -1, y1 = -1;
            int slotL = 264, slotR = 296, top = 131, bot = 168;

            a.page = AMITY_PAGE_HOME;
            a.localSeconds = stamp(2026, 12, 1, 19, 20);   /* 19:20:00 */
            b = a;
            b.localSeconds += 1;                            /* 19:20:01 */
            prev = (unsigned char *)malloc((size_t)SHOT_W * SHOT_H * 4);
            n++;
            if (!prev) {
                printf("hit test FAIL clock check: no memory\n");
                bad++;
            } else {
                amity_render(gDc, &a);
                memcpy(prev, gBits, (size_t)SHOT_W * SHOT_H * 4);
                amity_render(gDc, &b);
                for (cy = 0; cy < SHOT_H; cy++) {
                    for (cx = 0; cx < SHOT_W; cx++) {
                        px = (cy * SHOT_W + cx) * 4;
                        if (memcmp(prev + px, (unsigned char *)gBits + px, 4) != 0) {
                            diff++;
                            if (x0 < 0) { x0 = cx; y0 = cy; }
                            if (cx > x1) x1 = cx;
                            if (cy > y1) y1 = cy;
                        }
                    }
                }
                free(prev);
                if (diff == 0 || x0 < slotL - 2 || x1 > slotR + 2 ||
                    y0 < top - 2 || y1 > bot + 2) {
                    printf("hit test FAIL clock moved on +1s: diff=%d bbox (%d,%d)-(%d,%d)\n",
                           diff, x0, y0, x1, y1);
                    bad++;
                } else {
                    printf("clock +1s: diff=%d px, bbox inside slot (%d..%d, %d..%d)\n",
                           diff, slotL, slotR, top, bot);
                }
            }
        }

        /* детальные страницы (хост v105): карточки главной, строки ленты,
           кнопки прогноза/читателя/редактора будильника */
        {
            AmityState v;
            v = st;
            v.page = AMITY_PAGE_HOME;
            v.detailsOn = 1;
            struct { int x, y, expect; const char *what; } dhits[] = {
                { 400, 150, AMITY_ACT_WX_DETAIL,     "home weather card" },
                { 500, 150, AMITY_ACT_WX_DETAIL,     "home weather card right" },
                { 100, 150, AMITY_ACT_ALARM_EDIT,    "home clock card" },
                { 300, 150, AMITY_ACT_ALARM_EDIT,    "home clock card right" },
                { 200,  90, AMITY_ACT_NONE,          "gap between cards" }
            };
            for (i = 0; i < (int)(sizeof(dhits) / sizeof(dhits[0])); i++) {
                int got = amity_hit_test(&v, dhits[i].x, dhits[i].y);
                n++;
                if (got != dhits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           dhits[i].what, dhits[i].x, dhits[i].y, got, dhits[i].expect);
                    bad++;
                }
            }
            /* старый хост (без DETAILS): карточка погоды не кликабельна,
               редактор будильника (карточка часов) доступен всегда — правка
               живёт локально, ALARM_SET уходит при DETAILS|1 */
            v.detailsOn = 0;
            n++;
            if (amity_hit_test(&v, 400, 150) != AMITY_ACT_NONE) {
                printf("hit test FAIL weather card clickable without details\n");
                bad++;
            }
            n++;
            if (amity_hit_test(&v, 100, 150) != AMITY_ACT_ALARM_EDIT) {
                printf("hit test FAIL clock card not clickable without details\n");
                bad++;
            }
        }

        /* лента: строки открывают чтение только при DETAILS и id */
        {
            AmityState ns = st;
            ns.page = AMITY_PAGE_NEWS;
            fill_news(&ns);
            ns.detailsOn = 1;
            setstr(ns.newsId[0], sizeof(ns.newsId[0]),
                   "00112233445566778899aabbccddeeff");
            setstr(ns.newsId[1], sizeof(ns.newsId[1]),
                   "ffeeddccbbaa99887766554433221100");
            setstr(ns.newsId[2], sizeof(ns.newsId[2]),
                   "0123456789abcdef0123456789abcdef");
            setstr(ns.newsId[3], sizeof(ns.newsId[3]),
                   "fedcba9876543210fedcba9876543210");
            struct { int x, y, expect; const char *what; } nhits[] = {
                { 300, 142, AMITY_ACT_NEWS_OPEN_FIRST + 0, "news row 1" },
                { 300, 186, AMITY_ACT_NEWS_OPEN_FIRST + 1, "news row 2" },
                { 300, 274, AMITY_ACT_NEWS_OPEN_FIRST + 3, "news row 4" }
            };
            for (i = 0; i < (int)(sizeof(nhits) / sizeof(nhits[0])); i++) {
                int got = amity_hit_test(&ns, nhits[i].x, nhits[i].y);
                n++;
                if (got != nhits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           nhits[i].what, nhits[i].x, nhits[i].y, got, nhits[i].expect);
                    bad++;
                }
            }
            /* строка без id не кликабельна */
            ns.newsId[3][0] = 0;
            n++;
            if (amity_hit_test(&ns, 300, 274) != AMITY_ACT_NONE) {
                printf("hit test FAIL news row without id clickable\n");
                bad++;
            }
            /* старый хост: лента не открывает чтение */
            ns.detailsOn = 0;
            n++;
            if (amity_hit_test(&ns, 300, 142) != AMITY_ACT_NONE) {
                printf("hit test FAIL news row clickable without details\n");
                bad++;
            }
        }

        /* прогноз: кнопка назад */
        {
            AmityState wd = st;
            wd.page = AMITY_PAGE_WX_DETAIL;
            wd.detailsOn = 1;
            n++;
            if (amity_hit_test(&wd, 566, 398) != AMITY_ACT_WX_DETAIL_BACK) {
                printf("hit test FAIL wx detail back\n");
                bad++;
            }
        }

        /* читатель: назад, листание по страницам */
        {
            AmityState rd = st;
            rd.page = AMITY_PAGE_NEWS_READER;
            fill_news_reader(&rd);
            struct { int x, y, expect; const char *what; } rhits[] = {
                {  70, 398, AMITY_ACT_NEWS_READER_BACK, "reader back" },
                { 524, 398, AMITY_ACT_NEWS_READER_PREV, "reader prev" },
                { 592, 398, AMITY_ACT_NEWS_READER_NEXT, "reader next" }
            };
            for (i = 0; i < (int)(sizeof(rhits) / sizeof(rhits[0])); i++) {
                int got = amity_hit_test(&rd, rhits[i].x, rhits[i].y);
                n++;
                if (got != rhits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           rhits[i].what, rhits[i].x, rhits[i].y, got, rhits[i].expect);
                    bad++;
                }
            }
            /* на первой странице prev недоступен */
            rd.newsReaderPage = 1;
            n++;
            if (amity_hit_test(&rd, 524, 398) != AMITY_ACT_NONE) {
                printf("hit test FAIL reader prev on first page\n");
                bad++;
            }
            /* на последней странице next недоступен */
            rd.newsReaderPage = rd.newsReaderPages;
            n++;
            if (amity_hit_test(&rd, 592, 398) != AMITY_ACT_NONE) {
                printf("hit test FAIL reader next on last page\n");
                bad++;
            }
        }

        /* редактор будильника: столбцы часов/минут, тумблер, отмена/сохранение */
        {
            AmityState ae = st;
            ae.page = AMITY_PAGE_ALARM_EDIT;
            fill_alarm_edit(&ae);
            struct { int x, y, expect; const char *what; } ahits[] = {
                { 156, 142, AMITY_ACT_ALARM_EDIT_HPLUS,   "alarm H+" },
                { 156, 178, AMITY_ACT_ALARM_EDIT_HMINUS,  "alarm H-" },
                { 484, 142, AMITY_ACT_ALARM_EDIT_MPLUS,   "alarm M+" },
                { 484, 178, AMITY_ACT_ALARM_EDIT_MMINUS,  "alarm M-" },
                { 320, 211, AMITY_ACT_ALARM_EDIT_TOGGLE,  "alarm toggle" },
                {  94, 398, AMITY_ACT_ALARM_EDIT_BACK,    "alarm cancel" },
                { 546, 398, AMITY_ACT_ALARM_EDIT_SAVE,    "alarm save" }
            };
            for (i = 0; i < (int)(sizeof(ahits) / sizeof(ahits[0])); i++) {
                int got = amity_hit_test(&ae, ahits[i].x, ahits[i].y);
                n++;
                if (got != ahits[i].expect) {
                    printf("hit test FAIL %s at %d,%d: got %d want %d\n",
                           ahits[i].what, ahits[i].x, ahits[i].y, got, ahits[i].expect);
                    bad++;
                }
            }
        }

        printf("hit test: %d checks, %d failed\n", n, bad);
    }

    amity_shutdown();
    return 0;
}
