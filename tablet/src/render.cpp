#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "render.h"
#include "amity_assets.h"
#include "amity_strings.h"
#include "bmp_text.h"
#include "notes.h"

/* ---------- цвета ----------
   Половина цветов — переменные: тёмная тема (s->theme == 1) переопределяет
   их в apply_theme() перед отрисовкой кадра.  Константы ниже темы не меняют:
   статусные цвета, белый (заголовки и бумага заметок), заливка прогресса и
   «чернила» заметок/логотипа, которые обязаны оставаться тёмными на белой
   бумаге и на светлом баннере.  C_FACE_INK / C_FACE_GREY — текст поверх
   светлой лицевой панели часов: арт панели в обеих темах бледный, поэтому
   текст на ней всегда тёмный, иначе в тёмной теме он пропадает. */
static COLORREF C_SILVER, C_LIGHT, C_FACE, C_SHADOW, C_DARK, C_BLACK,
                C_NAVY, C_INK, C_WEEK_TEXT, C_HDR_TOP, C_HDR_BOT,
                C_BLUE_FACE, C_GREY_TXT, C_BAR_BG, C_CTRL_FACE;

#define C_WHITE     RGB(255,255,255)
#define C_GREEN     RGB(0,160,0)
#define C_AMBER     RGB(216,144,0)
#define C_RED       RGB(192,0,0)
#define C_BAR_FILL  RGB(64,96,200)
#define C_NOTE_INK  RGB(0,0,64)     /* чернила заметок на белой бумаге */
#define C_LOGO_INK  RGB(0,0,64)     /* подпись на светлом баннере */
#define C_FACE_INK  RGB(0,0,64)     /* текст на светлой лицевой панели часов */
#define C_FACE_GREY RGB(96,96,96)   /* неактивный текст на светлой лицевой панели */

/* Светлая палитра — значения по умолчанию.  Тёмная: хром (панели, поля,
   текст, шапки) переходит в тёмно-серое с светлым текстом; арт (баннер,
   лицевая панель часов, иконки) остаётся как есть, чтобы пиксель-арт не
   перекрашивать.  Текст по-прежнему читается: светлый на тёмных панелях. */
static void apply_theme(int dark)
{
    if (dark) {
        C_SILVER    = RGB(56, 56, 56);    /* панели */
        C_LIGHT     = RGB(168, 168, 168); /* верхняя грань */
        C_FACE      = RGB(48, 48, 48);    /* фон страницы */
        C_SHADOW    = RGB(24, 24, 24);
        C_DARK      = RGB(12, 12, 12);
        C_BLACK     = RGB(232, 232, 232); /* текст на панелях */
        C_NAVY      = RGB(0, 128, 255);
        C_INK       = RGB(204, 212, 255);
        C_WEEK_TEXT = RGB(176, 186, 255);
        C_HDR_TOP   = RGB(64, 80, 160);
        C_HDR_BOT   = RGB(28, 36, 88);
        C_BLUE_FACE = RGB(72, 88, 168);
        C_GREY_TXT  = RGB(176, 176, 176);
        C_BAR_BG    = RGB(36, 36, 64);
        /* Лицевая кнопок транспорта: в тёмной теме светлая, чтобы тёмные
           иконки пиксель-арта (тёмно-серый 64,64,64) читались. */
        C_CTRL_FACE = RGB(176, 176, 176);
    } else {
        C_SILVER    = RGB(192, 192, 192);
        C_LIGHT     = RGB(255, 255, 255);
        C_FACE      = RGB(223, 223, 223);
        C_SHADOW    = RGB(128, 128, 128);
        C_DARK      = RGB(64, 64, 64);
        C_BLACK     = RGB(0, 0, 0);
        C_NAVY      = RGB(0, 0, 128);
        C_INK       = RGB(0, 0, 64);
        C_WEEK_TEXT = RGB(32, 48, 112);
        C_HDR_TOP   = RGB(138, 163, 236);
        C_HDR_BOT   = RGB(74, 99, 192);
        C_BLUE_FACE = RGB(154, 176, 232);
        C_GREY_TXT  = RGB(96, 96, 96);
        C_BAR_BG    = RGB(232, 236, 252);
        C_CTRL_FACE = RGB(192, 192, 192); /* как серебро панели */
    }
}

/* ---------- язык интерфейса ----------
   Выбор строки по sLang (копия s->lang, ставится в amity_render).  Для
   каждого ключа amity_strings.h даёт пару S_* (русский) и S_*_EN (English);
   LS() возвращает нужную.  В английской теме строки чистые ASCII и уходят
   на GDI даже на западной Windows 95. */
static int sLang; /* 0 — русский, 1 — English */

static const char *LS(const char *ru, const char *en)
{
    return sLang ? en : ru;
}

/* ---------- состояние рендерера ---------- */
static HDC sDc;
static HBITMAP sBmp;
static HGDIOBJ sOldBmp;
static unsigned int *sBits;
static int sW = AMITY_W, sH = AMITY_H;

static HFONT fSmall, fBold, fHead, fBig, fTitle, fTiny, fLogo, fLogoSub;
static HFONT fCur;

/* Программный растровый текст включён (западная Windows 95). Считается один
   раз в amity_init: на Win9x с ACP != 1251 строки с не-ASCII байтами рисует
   bmp_text_render, чистый ASCII — по-прежнему GDI. */
static int sUseBmpText;

static unsigned int *sImg[sizeof(amity_images) / sizeof(amity_images[0])];

typedef struct {
    int r, g, b;
} Rgb;

static Rgb rgb(int r, int g, int b)
{
    Rgb v;
    v.r = r; v.g = g; v.b = b;
    return v;
}

static Rgb sPal[AMITY_PALETTE_COUNT];

/* 16-цветный вывод (VGA 640x480x4bpp): GDI схлопывает светлые градиенты
   часового арта в белый. Для часовых ассетов декодируем жёсткие цвета из
   16-цветной палитры, чтобы цифры и панель читались. Остальные ассеты и
   будильник (dig_sm) декодируются как обычно. */
static int sLowColor;                 /* BITSPIXEL*PLANES <= 4 */
static Rgb sPalDig[AMITY_PALETTE_COUNT];   /* dig_big / dig_sec */
static Rgb sPalFace[AMITY_PALETTE_COUNT];  /* AMITY_IMG_CLOCK_FACE */

/* ---------- утилиты ---------- */
static unsigned int Pix(COLORREF c)
{
    return ((unsigned int)(c & 0xFF) << 16) | (unsigned int)(c & 0xFF00) |
           ((unsigned int)(c >> 16) & 0xFF);
}

static void Fill(int x, int y, int w, int h, COLORREF c)
{
    unsigned int v = Pix(c);
    int i, j;
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sW) w = sW - x;
    if (y + h > sH) h = sH - y;
    for (j = 0; j < h; j++) {
        unsigned int *row = sBits + (y + j) * sW + x;
        for (i = 0; i < w; i++) row[i] = v;
    }
}

static void HLine(int x, int y, int w, COLORREF c) { Fill(x, y, w, 1, c); }
static void VLine(int x, int y, int h, COLORREF c) { Fill(x, y, 1, h, c); }

/* Затемнение уже нарисованного участка: каждый канал делится пополам.
   Применяется под модальным окном будильника, чтобы экран за ним
   оставался узнаваемым, а не превращался в серый прямоугольник. */
static void DimRect(int x, int y, int w, int h)
{
    int i, j;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sW) w = sW - x;
    if (y + h > sH) h = sH - y;
    if (w <= 0 || h <= 0) return;
    for (j = 0; j < h; j++) {
        unsigned int *row = sBits + (y + j) * sW + x;
        for (i = 0; i < w; i++)
            row[i] = (row[i] >> 1) & 0x007F7F7Fu;
    }
}

/* честный пиксель-арт: полутон из одиночных пикселей */
static void Dither(int x, int y, int w, int h, COLORREF a, COLORREF b)
{
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            Fill(x + i, y + j, 1, 1, (((x + i) + (y + j)) & 1) ? a : b);
}

static void Bevel(int x, int y, int w, int h, int raised)
{
    COLORREF tl = raised ? C_LIGHT : C_DARK;
    COLORREF br = raised ? C_DARK : C_LIGHT;
    HLine(x, y, w, tl);
    VLine(x, y, h, tl);
    HLine(x, y + h - 1, w, br);
    VLine(x + w - 1, y, h, br);
    HLine(x + 1, y + h - 2, w - 2, raised ? C_SHADOW : C_LIGHT);
    VLine(x + w - 2, y + 1, h - 2, raised ? C_SHADOW : C_LIGHT);
}

static void Panel(int x, int y, int w, int h)
{
    Fill(x, y, w, h, C_SILVER);
    Bevel(x, y, w, h, 1);
}

static void Sunken(int x, int y, int w, int h)
{
    Fill(x, y, w, h, C_SILVER);
    Bevel(x, y, w, h, 0);
}

/* Кнопка с собственной лицевой (не серебром панели): C_CTRL_FACE.  В тёмной
   теме лицевая светлая, чтобы тёмные иконки арта читались.  Неактивная
   кнопка утоплена (Bevel вниз) — «нажата и не работает», как в Win95. */
static void CtrlButton(int x, int y, int w, int h, int enabled)
{
    Fill(x, y, w, h, C_CTRL_FACE);
    Bevel(x, y, w, h, enabled ? 1 : 0);
}

static void SetF(HFONT f)
{
    if (fCur != (HFONT)f) {
        SelectObject(sDc, f);
        fCur = f;
    }
}

/* Есть ли в строке байты >= 0x80 (не-ASCII CP1251)?  Такие строки на
   западной Win9x уходят в растровый путь, чистый ASCII остаётся на GDI. */
static int HasNonAscii(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p >= 0x80) return 1;
        p++;
    }
    return 0;
}

static int UseBmpText(const char *s)
{
    return sUseBmpText && HasNonAscii(s);
}

static int TextW(const char *s, HFONT f)
{
    if (UseBmpText(s)) return bmp_text_width(s);
    SIZE sz;
    SetF(f);
    GetTextExtentPoint32A(sDc, s, (int)strlen(s), &sz);
    return sz.cx;
}

static void Text(int x, int y, const char *s, COLORREF c, HFONT f)
{
    if (UseBmpText(s)) {
        bmp_text_render(sBits, sW, sH, x, y, s, Pix(c));
        return;
    }
    SetF(f);
    SetTextColor(sDc, c);
    TextOutA(sDc, x, y, s, (int)strlen(s));
}

static void TextRight(int right, int y, const char *s, COLORREF c, HFONT f)
{
    Text(right - TextW(s, f), y, s, c, f);
}

/* обрезка длинной строки с многоточием */
static void TextClip(int x, int y, int w, const char *s, COLORREF c, HFONT f)
{
    char buf[128];
    int len;
    if (TextW(s, f) <= w) {
        Text(x, y, s, c, f);
        return;
    }
    len = (int)strlen(s);
    if (len > (int)sizeof(buf) - 1) len = (int)sizeof(buf) - 1;
    strncpy(buf, s, (size_t)len);
    buf[len] = 0;
    /* убираем по символу с конца, пока строка с многоточием не влезет */
    while (len > 3 && TextW(buf, f) > w) {
        len--;
        buf[len] = 0;
    }
    if (len < 3) {
        Text(x, y, "", c, f);
        return;
    }
    buf[len - 3] = '.';
    buf[len - 2] = '.';
    buf[len - 1] = '.';
    Text(x, y, buf, c, f);
}

static void TextCenter(int x, int w, int y, const char *s, COLORREF c, HFONT f)
{
    Text(x + (w - TextW(s, f)) / 2, y, s, c, f);
}

/* ---------- дата и время ---------- */
static int DaysInMonth(int y, int m)
{
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 30;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}

/* дни от 1970-01-01 для гражданской даты */
static long CivilDays(int y, int m, int d)
{
    long days = 0;
    int yy, mm;
    long era, yoe, doy, doe;
    yy = y - (m <= 2 ? 1 : 0);
    era = (yy >= 0 ? yy : yy - 399) / 400;
    yoe = yy - era * 400;
    mm = m + (m > 2 ? -3 : 9);
    doy = (153 * mm + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    days = era * 146097 + doe - 719468;
    return days;
}

static void FromDays(long z, int *y, int *m, int *d)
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

static void SplitLocal(__int64 secs, int *Y, int *M, int *D, int *h, int *mi, int *s)
{
    long days, rem;
    __int64 v = secs;
    if (v < 0) v = 0;
    days = (long)(v / 86400);
    rem = (long)(v % 86400);
    *h = (int)(rem / 3600);
    *mi = (int)((rem / 60) % 60);
    *s = (int)(rem % 60);
    FromDays(days, Y, M, D);
}

/* 0 = понедельник */
static int WeekdayMon(int y, int m, int d)
{
    long days = CivilDays(y, m, d);
    return (int)((days + 3) % 7);
}

static void FmtTime(char *buf, int h, int m)
{
    sprintf(buf, "%02d:%02d", h, m);
}

/* ---------- крупные цифры ----------
   Цифры часов — готовые пиксель-арт глифы из amity_assets.h (наборы dig_big и
   dig_sm). Рисование сводится к блитам, поэтому форма цифр не зависит от
   округлений при вычислении сегментов. */
static void Blit(int img, int x, int y);     /* определён ниже */

/* Промежуток между глифами часов. Сами глифы уже имеют поля, поэтому
   значение небольшое. */
#define CLOCK_GAP 3

static int DigIndex(int first, char ch)
{
    if (ch >= '0' && ch <= '9') return first + (ch - '0');
    if (ch == ':') return first + 10;
    return first + 11;
}

static int DigW(int first, char ch)
{
    return amity_images[DigIndex(first, ch)].w;
}

static int DigH(int first)
{
    return amity_images[first].h;
}

static int ClockWidth(int first, int hh, int mm)
{
    char s[8];
    int i, total = 0, gap = CLOCK_GAP;
    sprintf(s, "%02d:%02d", hh, mm);
    for (i = 0; s[i]; i++) total += DigW(first, s[i]);
    total += gap * (i - 1);
    return total;
}

static void DrawClock(int cx, int cy, int first, int hh, int mm)
{
    char s[8];
    int i, x, gap = CLOCK_GAP;
    sprintf(s, "%02d:%02d", hh, mm);
    x = cx - ClockWidth(first, hh, mm) / 2;
    for (i = 0; s[i]; i++) {
        Blit(DigIndex(first, s[i]), x, cy);
        x += DigW(first, s[i]) + gap;
    }
}

/* ---------- изображения ---------- */

/* Палитра для изображения: в 16-цветном режиме у часовых ассетов жёсткие
   цвета, остальные ассеты и будильник (dig_sm) — как обычно. */
static const Rgb *PaletteFor(int img)
{
    if (!sLowColor) return sPal;
    if (img >= AMITY_IMG_DIG_BIG_0 && img <= AMITY_IMG_DIG_BIG_DASH) return sPalDig;
    if (img >= AMITY_IMG_DIG_SEC_0 && img <= AMITY_IMG_DIG_SEC_DASH) return sPalDig;
    if (img == AMITY_IMG_CLOCK_FACE) return sPalFace;
    return sPal;
}

static int RleDecode(const unsigned char *src, int bytes, unsigned int *dst,
                     int pixels, const Rgb *pal)
{
    int i = 0, n = 0;
    while (i + 1 < bytes && n < pixels) {
        int run = src[i++];
        int idx = src[i++];
        unsigned int v;
        if (idx == 255) v = 0xFF000000u;      /* прозрачный */
        else v = (((unsigned int)pal[idx].r) << 16) |
                 (((unsigned int)pal[idx].g) << 8) |
                 ((unsigned int)pal[idx].b);
        while (run-- > 0 && n < pixels) dst[n++] = v;
    }
    return n;
}

static void Blit(int img, int x, int y)
{
    const AmityImage *im = &amity_images[img];
    int i, j;
    unsigned int *src = sImg[img];
    unsigned int *dst;
    if (!src) return;
    for (j = 0; j < im->h; j++) {
        int py = y + j;
        if (py < 0 || py >= sH) continue;
        dst = sBits + py * sW;
        for (i = 0; i < im->w; i++) {
            int px = x + i;
            unsigned int v;
            if (px < 0 || px >= sW) continue;
            v = src[j * im->w + i];
            if ((v >> 24) == 0xFF) continue;
            dst[px] = v;
        }
    }
}

/* Приглушённый блит: каждый канал готовой картинки делится пополам, как
   DimRect.  Иконки неактивных кнопок так выглядят «выключенными», но
   остаются узнаваемыми. */
static void BlitDim(int img, int x, int y)
{
    const AmityImage *im = &amity_images[img];
    int i, j;
    unsigned int *src = sImg[img];
    unsigned int *dst;
    if (!src) return;
    for (j = 0; j < im->h; j++) {
        int py = y + j;
        if (py < 0 || py >= sH) continue;
        dst = sBits + py * sW;
        for (i = 0; i < im->w; i++) {
            int px = x + i;
            unsigned int v;
            if (px < 0 || px >= sW) continue;
            v = src[j * im->w + i];
            if ((v >> 24) == 0xFF) continue;
            dst[px] = (v >> 1) & 0x007F7F7Fu;
        }
    }
}

static int ImgW(int img) { return amity_images[img].w; }
static int ImgH(int img) { return amity_images[img].h; }

/* ---------- общие элементы ---------- */
static void HeaderBar(int x, int y, int w, int h)
{
    Fill(x, y, w, h, C_HDR_BOT);
    Fill(x, y, w, h / 2, C_HDR_TOP);
    Dither(x, y + h / 2, w, h / 2, C_HDR_TOP, C_HDR_BOT);
}

/* Заголовок окна и строка меню удалены целиком: клиент работает без рамки,
   «как полноэкранный», 640x480 в 1:1.  Название программы живёт на
   декоративном баннере вверху; закрытие — клавишей Esc.  Освободившиеся
   34px отданы баннеру и телу страницы, пустой полосы над баннером нет. */

static void DrawBanner(AmityState *s)
{
    Blit(AMITY_IMG_BANNER, 0, 0);
    /* Название программы: системный шрифт с жёсткой тенью. В Windows 95
       GDI не сглаживает текст, поэтому буквы остаются пиксельными.
       Баннер — светлый арт в обеих темах, подпись остаётся тёмной. */
    Text(19, 14, "AMiTY", C_LOGO_INK, fLogo);
    Text(18, 12, "AMiTY", C_WHITE, fLogo);
    Text(21, 44, "Control Center", C_LOGO_INK, fLogoSub);
    Text(20, 42, "Control Center", C_WHITE, fLogoSub);
    /* Состояние связи намеренно не выводится здесь: индикатор живёт в строке
       состояния, чтобы не спорить с планетой и кольцом на баннере. */
    /* Кнопка «Заметки» — пятая функциональность отдельной кнопкой на чистой
       нижней полосе баннера; четыре вкладки навигации не трогаем. На странице
       заметок кнопка рисуется «нажатой», как активная вкладка. */
    if (s && s->page == AMITY_PAGE_NOTES)
        Sunken(168, 62, 104, 20);
    else
        Panel(168, 62, 104, 20);
    Blit(AMITY_IMG_NOTE, 172, 64);
    Text(192, 64, LS(S_NOTES, S_NOTES_EN), C_BLACK, fBold);
    /* Кнопка «Файлы» — на чистой полосе баннера правее «Заметок» (планета
       начинается за x примерно 480, полоса 320..419 остаётся однотонной). */
    if (s && s->page == AMITY_PAGE_FILES)
        Sunken(320, 62, 100, 20);
    else
        Panel(320, 62, 100, 20);
    Blit(AMITY_IMG_DISC, 324, 64);
    Text(344, 64, LS(S_FILES, S_FILES_EN), C_BLACK, fBold);
}

/* ---------- страницы ---------- */
/* Часы на главной: HH:MM:SS фиксированными слотами.  Арт dig_big — 42x54
   (крупное двоеточие 13px), dig_sec — 32x37 (мелкое двоеточие 11px).
   Слоты постоянны: при смене секунд цифра меняется внутри своего слота,
   часы не двигаются, строка остаётся отцентрированной. */
#define AMITY_DIG_MAIN_W 42
#define AMITY_DIG_MAIN_H 54
#define AMITY_DIG_MAIN_COLON_W 13
#define AMITY_DIG_SEC_W 32
#define AMITY_DIG_SEC_H 37
#define AMITY_DIG_SEC_COLON_W 11

static void DrawMainClock(int x, int y, int w, int hh, int mi, int ss)
{
    char s[16];
    int total = 2 * AMITY_DIG_MAIN_W + AMITY_DIG_MAIN_COLON_W +
                2 * AMITY_DIG_MAIN_W + AMITY_DIG_SEC_COLON_W +
                2 * AMITY_DIG_SEC_W;
    int mainTop = y + 22;               /* верх крупных цифр 54px */
    int baseline = mainTop + AMITY_DIG_MAIN_H;
    int secTop = baseline - AMITY_DIG_SEC_H;   /* секунды по базовой линии */
    int px = x + w / 2 - total / 2;
    int slot[8];
    int i;

    sprintf(s, "%02d:%02d:%02d", hh, mi, ss);

    /* слоты слева направо: H1 H2 : M1 M2 : S1 S2 */
    slot[0] = px;
    slot[1] = slot[0] + AMITY_DIG_MAIN_W;
    slot[2] = slot[1] + AMITY_DIG_MAIN_W;
    slot[3] = slot[2] + AMITY_DIG_MAIN_COLON_W;
    slot[4] = slot[3] + AMITY_DIG_MAIN_W;
    slot[5] = slot[4] + AMITY_DIG_MAIN_W;
    slot[6] = slot[5] + AMITY_DIG_SEC_COLON_W;
    slot[7] = slot[6] + AMITY_DIG_SEC_W;

    for (i = 0; i < 8; i++) {
        if (i <= 4) {
            /* HH:MM — крупное семейство dig_big */
            Blit(DigIndex(AMITY_IMG_DIG_BIG_FIRST, s[i]), slot[i], mainTop);
        } else {
            /* :SS — мелкое семейство dig_sec, по базовой линии */
            Blit(DigIndex(AMITY_IMG_DIG_SEC_FIRST, s[i]), slot[i], secTop);
        }
    }
}

static void DrawClockPanel(AmityState *s, int x, int y, int w, int h)
{
    int Y, M, D, hh, mi, ss;
    char buf[96];
    int wd;
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 18);
    Blit(AMITY_IMG_CAL, x + 5, y + 3);
    SplitLocal(s->localSeconds, &Y, &M, &D, &hh, &mi, &ss);
    wd = WeekdayMon(Y, M, D);
    /* дата: "Вторник · 13 ноября" — месяц в родительном падеже (в английском
       падежей нет, month_gen_*_EN совпадают с month_*_EN) */
    {
        const char *dayName[7] = { LS(S_DAY_1, S_DAY_1_EN), LS(S_DAY_2, S_DAY_2_EN),
                                   LS(S_DAY_3, S_DAY_3_EN), LS(S_DAY_4, S_DAY_4_EN),
                                   LS(S_DAY_5, S_DAY_5_EN), LS(S_DAY_6, S_DAY_6_EN),
                                   LS(S_DAY_0, S_DAY_0_EN) };
        const char *monGen[12] = { LS(S_MONTH_GEN_1, S_MONTH_GEN_1_EN),
                                   LS(S_MONTH_GEN_2, S_MONTH_GEN_2_EN),
                                   LS(S_MONTH_GEN_3, S_MONTH_GEN_3_EN),
                                   LS(S_MONTH_GEN_4, S_MONTH_GEN_4_EN),
                                   LS(S_MONTH_GEN_5, S_MONTH_GEN_5_EN),
                                   LS(S_MONTH_GEN_6, S_MONTH_GEN_6_EN),
                                   LS(S_MONTH_GEN_7, S_MONTH_GEN_7_EN),
                                   LS(S_MONTH_GEN_8, S_MONTH_GEN_8_EN),
                                   LS(S_MONTH_GEN_9, S_MONTH_GEN_9_EN),
                                   LS(S_MONTH_GEN_10, S_MONTH_GEN_10_EN),
                                   LS(S_MONTH_GEN_11, S_MONTH_GEN_11_EN),
                                   LS(S_MONTH_GEN_12, S_MONTH_GEN_12_EN) };
        sprintf(buf, "%s \xb7 %d %s", dayName[wd], D, monGen[(M - 1 + 12) % 12]);
    }
    Text(x + 24, y + 4, buf, C_WHITE, fBold);

    /* металлическая лицевая панель часов 316x86: под цифрами и строкой
       будильника, край панели и заголовок не задевает */
    Blit(AMITY_IMG_CLOCK_FACE, x + 2, y + 20);

    DrawMainClock(x, y, w, hh, mi, ss);

    /* будильник — ниже цифр, не вплотную к краю панели.  Текст лежит на
       светлой лицевой панели часов (арт, в обеих темах бледный), поэтому
       чернила фиксированные тёмные — иначе в тёмной теме легенда пропадает. */
    Blit(AMITY_IMG_ALARM, x + 6, y + h - 28);
    if (s->alarmEnabled) {
        char ab[8];
        FmtTime(ab, s->alarmHour, s->alarmMin);
        sprintf(buf, "%s: %s", LS(S_ALARM, S_ALARM_EN), ab);
        Text(x + 26, y + h - 26, buf, C_FACE_INK, fSmall);
    } else {
        Text(x + 26, y + h - 26, LS(S_ALARM_OFF, S_ALARM_OFF_EN), C_FACE_GREY, fSmall);
    }
}

static void DrawWeatherPanel(AmityState *s, int x, int y, int w, int h)
{
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 18);
    Blit(AMITY_IMG_SUN, x + 5, y + 3);
    Text(x + 24, y + 4, LS(S_WEATHER, S_WEATHER_EN), C_WHITE, fBold);
    Blit(AMITY_IMG_WEATHER, x + 8, y + 26);
    if (s->weatherValid) {
        Text(x + 84, y + 30, s->weatherTemp, C_INK, fBig);
        TextClip(x + 84, y + 58, w - 92, s->weatherText, C_GREY_TXT, fSmall);
    } else {
        Text(x + 84, y + 40, LS(S_WEATHER_NA, S_WEATHER_NA_EN), C_GREY_TXT, fBold);
    }
}

static void DrawMacros(AmityState *s, int x, int y, int w, int h)
{
    int i;
    int cw = (w - 8) / 3;
    int ch = (h - 4) / 2;
    for (i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int cx = x + col * (cw + 4);
        int cy = y + row * (ch + 4);
        int bx = cx + 4, by = cy + 4;
        Panel(cx, cy, cw, ch);
        Sunken(bx, by, 46, 46);
        Fill(bx + 11, by + 11, 24, 24, C_FACE);
        if (i < s->macroCount) {
            static const int icons[7] = { AMITY_IMG_MW_PLAY, AMITY_IMG_MW_BROWSER, AMITY_IMG_MW_MUSIC,
                                          AMITY_IMG_MW_TERM, AMITY_IMG_MW_LAMP, AMITY_IMG_MW_LOCK,
                                          AMITY_IMG_MW_NOTE };
            int ic = s->macros[i].icon;
            if (ic < 0 || ic > 6) ic = 0;
            Blit(icons[ic], bx + 11, by + 11);
            TextClip(cx + 56, cy + 8, cw - 62, s->macros[i].label, C_BLACK, fBold);
            if (s->macroResult >= 0 && s->macroResultId == s->macros[i].id) {
                Text(cx + 56, cy + 26, s->macroResult == 0 ? LS(S_MACRO_SENT, S_MACRO_SENT_EN)
                                                           : LS(S_MACRO_ERROR, S_MACRO_ERROR_EN),
                     s->macroResult == 0 ? C_GREEN : C_RED, fSmall);
            }
        } else {
            Text(cx + 56, cy + 12, "-", C_GREY_TXT, fSmall);
        }
    }
}

static void FmtTrackTime(char *buf, int secs)
{
    int m, s;
    if (secs < 0) secs = 0;
    m = secs / 60;
    s = secs % 60;
    sprintf(buf, "%d:%02d", m, s);
}

static void DrawNowPlaying(AmityState *s, int x, int y, int w, int h)
{
    int barX, barY, barW;
    char buf[24];
    Panel(x, y, w, h);
    Blit(AMITY_IMG_DISC, x + 8, y + 12);
    Text(x + 30, y + 5, LS(S_NOW_PLAYING, S_NOW_PLAYING_EN), C_BLACK, fBold);
    if (s->trackValid) {
        TextClip(x + 30, y + 24, 210, s->track, C_INK, fSmall);
    } else {
        Text(x + 30, y + 24, LS(S_NOTHING_PLAYING, S_NOTHING_PLAYING_EN), C_GREY_TXT, fSmall);
    }
    barX = AMITY_NOW_BAR_X;
    barY = AMITY_NOW_BAR_Y;
    barW = AMITY_NOW_BAR_W;

    if (s->trackValid) {
        /* реальные цифры: прошло и всего, слева и справа от полосы */
        FmtTrackTime(buf, s->trackPosSec);
        TextRight(barX - 4, y + 14, buf, C_BLACK, fTiny);
        FmtTrackTime(buf, s->trackLenSec);
        Text(barX + barW + 6, y + 14, buf, C_BLACK, fTiny);
    }

    Sunken(barX, barY, barW, AMITY_NOW_BAR_H);
    if (s->trackValid && s->trackLenSec > 0) {
        int pos = s->trackPosSec;
        int fillW;
        if (pos < 0) pos = 0;
        if (pos > s->trackLenSec) pos = s->trackLenSec;
        fillW = (barW - 2) * pos / s->trackLenSec;
        Fill(barX + 1, barY + 1, fillW, AMITY_NOW_BAR_H - 2, C_BAR_FILL);
        Dither(barX + 1, barY + 1, fillW, 2, C_HDR_TOP, C_BAR_FILL);
        /* Бегунок рисуем только при честно доступной перемотке: полоса не
           выглядит нажимаемой, когда хост перемотку не поддерживает. */
        if (s->trackSeekable) {
            int kx = barX + 1 + fillW - 3;
            if (kx < barX + 1) kx = barX + 1;
            if (kx > barX + barW - 4) kx = barX + barW - 4;
            Fill(kx, barY + 2, 4, AMITY_NOW_BAR_H - 4, C_NAVY);
            Fill(kx + 1, barY + 3, 2, AMITY_NOW_BAR_H - 6, C_HDR_TOP);
        }
    }
    /* кнопки управления: нажимаются только при валидном треке.  Лицевая —
       C_CTRL_FACE (в светлой теме как серебро панели, в тёмной светлее,
       чтобы тёмные иконки арта читались).  Без трека кнопки утоплены и
       иконки приглушены половинной яркостью — неактивны, но узнаваемы. */
    {
        int bw = 30, bh = 26, by = y + (h - bh) / 2;
        int bx = x + w - 3 * (bw + 3) - 4;
        int en = s->trackValid ? 1 : 0;
        int playIcon = s->trackPlaying ? AMITY_IMG_PAUSE : AMITY_IMG_PLAY;
        CtrlButton(bx, by, bw, bh, en);
        if (en) Blit(AMITY_IMG_PREV, bx + 7, by + 5);
        else    BlitDim(AMITY_IMG_PREV, bx + 7, by + 5);
        CtrlButton(bx + bw + 3, by, bw, bh, en);
        if (en) Blit(playIcon, bx + bw + 10, by + 5);
        else    BlitDim(playIcon, bx + bw + 10, by + 5);
        CtrlButton(bx + 2 * (bw + 3), by, bw, bh, en);
        if (en) Blit(AMITY_IMG_NEXT, bx + 2 * (bw + 3) + 7, by + 5);
        else    BlitDim(AMITY_IMG_NEXT, bx + 2 * (bw + 3) + 7, by + 5);
    }
}

/* Режим расширенного календаря (хост v102): события выбранного дня пришли
   через CAL_EVENTS_* и странично листаются.  Для старого хоста список
   остаётся прежним — из месячных маркеров CAL_DAY. */
static int EventsMode(const AmityState *s)
{
    return s->featureOn &&
           s->calEventsYear == s->calYear &&
           s->calEventsMonth == s->calMonth &&
           s->calEventsDay == s->calSelectedDay;
}

static void DrawCalendarPage(AmityState *s, int x, int y, int w, int h)
{
    int Y = s->calYear, M = s->calMonth;
    int first, dim, i;
    int gridX = x + 10, gridY = y + 56;
    int cw = 50, chh = 30;
    int listX = x + 10 + 7 * cw + 12;
    int listW = w - (listX - x) - 12;
    char buf[128];
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_CAL, x + 6, y + 4);
    {
        const char *monName[12] = { LS(S_MONTH_1, S_MONTH_1_EN), LS(S_MONTH_2, S_MONTH_2_EN),
                                    LS(S_MONTH_3, S_MONTH_3_EN), LS(S_MONTH_4, S_MONTH_4_EN),
                                    LS(S_MONTH_5, S_MONTH_5_EN), LS(S_MONTH_6, S_MONTH_6_EN),
                                    LS(S_MONTH_7, S_MONTH_7_EN), LS(S_MONTH_8, S_MONTH_8_EN),
                                    LS(S_MONTH_9, S_MONTH_9_EN), LS(S_MONTH_10, S_MONTH_10_EN),
                                    LS(S_MONTH_11, S_MONTH_11_EN), LS(S_MONTH_12, S_MONTH_12_EN) };
        sprintf(buf, "%s %d", monName[(M - 1 + 12) % 12], Y);
    }
    Text(x + 26, y + 4, buf, C_WHITE, fBold);
    /* кнопки листания */
    Panel(x + w - 62, y + 4, 24, 16);
    TextCenter(x + w - 62, 24, y + 5, "<", C_BLACK, fBold);
    Panel(x + w - 34, y + 4, 24, 16);
    TextCenter(x + w - 34, 24, y + 5, ">", C_BLACK, fBold);

    /* шапка дней недели */
    {
        const char *wd[7] = { LS(S_WEEK_MON, S_WEEK_MON_EN), LS(S_WEEK_TUE, S_WEEK_TUE_EN),
                              LS(S_WEEK_WED, S_WEEK_WED_EN), LS(S_WEEK_THU, S_WEEK_THU_EN),
                              LS(S_WEEK_FRI, S_WEEK_FRI_EN), LS(S_WEEK_SAT, S_WEEK_SAT_EN),
                              LS(S_WEEK_SUN, S_WEEK_SUN_EN) };
        for (i = 0; i < 7; i++)
            TextCenter(gridX + i * cw, cw, gridY - 18, wd[i], C_WEEK_TEXT, fSmall);
    }

    first = WeekdayMon(Y, M, 1);
    dim = DaysInMonth(Y, M);
    for (i = 0; i < 42; i++) {
        int gx = gridX + (i % 7) * cw;
        int gy = gridY + (i / 7) * chh;
        int dayNum = i - first + 1;
        int hasEvent = 0, k;
        if (dayNum < 1 || dayNum > dim) {
            /* дни соседних месяцев не рисуем вовсе: пустые рамки выглядели
               как ячейки, доступные для нажатия */
            Fill(gx, gy, cw - 2, chh - 2, C_SILVER);
            continue;
        }
        Fill(gx, gy, cw - 2, chh - 2, C_BAR_BG);
        HLine(gx, gy, cw - 2, C_FACE);
        VLine(gx, gy, chh - 2, C_FACE);
        for (k = 0; k < s->calCount; k++) {
            if (s->cal[k].year == Y && s->cal[k].month == M && s->cal[k].day == dayNum) {
                hasEvent = 1;
                break;
            }
        }
        if (dayNum == s->calSelectedDay) {
            Fill(gx + 1, gy + 1, cw - 4, chh - 4, C_BLUE_FACE);
            Dither(gx + 1, gy + 1, cw - 4, chh - 4, C_BLUE_FACE, C_HDR_TOP);
        }
        sprintf(buf, "%d", dayNum);
        Text(gx + 4, gy + 8, buf, C_BLACK, fBold);
        if (hasEvent) {
            Fill(gx + cw - 12, gy + 10, 5, 5, C_GREEN);
        }
    }

    /* список событий — во всю высоту страницы, чтобы не оставалось пустоты */
    {
        int listTop = gridY - 18;
        int listH = (y + h - 12) - listTop;
        int evMode = EventsMode(s);
        Panel(listX, listTop, listW, listH);
        HeaderBar(listX + 2, listTop + 2, listW - 4, 16);
        Text(listX + 6, listTop + 3, LS(S_EVENTS, S_EVENTS_EN), C_WHITE, fSmall);
        if (evMode) {
            /* номер страницы и листание — все события дня доступны */
            int page = s->calEventsOffset / AMITY_MAX_CAL_EVENTS + 1;
            int pages = (s->calEventsTotal + AMITY_MAX_CAL_EVENTS - 1) /
                        AMITY_MAX_CAL_EVENTS;
            if (pages < 1) pages = 1;
            sprintf(buf, LS(S_CAL_PAGE_OF, S_CAL_PAGE_OF_EN), page, pages);
            TextRight(listX + listW - 58, listTop + 3, buf, C_WHITE, fTiny);
            Panel(listX + listW - 52, listTop + 2, 24, 16);
            TextCenter(listX + listW - 52, 24, listTop + 3, "<", C_BLACK, fBold);
            Panel(listX + listW - 24, listTop + 2, 24, 16);
            TextCenter(listX + listW - 24, 24, listTop + 3, ">", C_BLACK, fBold);
        }
        {
            const char *monGen[12] = { LS(S_MONTH_GEN_1, S_MONTH_GEN_1_EN),
                                       LS(S_MONTH_GEN_2, S_MONTH_GEN_2_EN),
                                       LS(S_MONTH_GEN_3, S_MONTH_GEN_3_EN),
                                       LS(S_MONTH_GEN_4, S_MONTH_GEN_4_EN),
                                       LS(S_MONTH_GEN_5, S_MONTH_GEN_5_EN),
                                       LS(S_MONTH_GEN_6, S_MONTH_GEN_6_EN),
                                       LS(S_MONTH_GEN_7, S_MONTH_GEN_7_EN),
                                       LS(S_MONTH_GEN_8, S_MONTH_GEN_8_EN),
                                       LS(S_MONTH_GEN_9, S_MONTH_GEN_9_EN),
                                       LS(S_MONTH_GEN_10, S_MONTH_GEN_10_EN),
                                       LS(S_MONTH_GEN_11, S_MONTH_GEN_11_EN),
                                       LS(S_MONTH_GEN_12, S_MONTH_GEN_12_EN) };
            sprintf(buf, "%d %s", s->calSelectedDay, monGen[(M - 1 + 12) % 12]);
            Text(listX + 8, listTop + 24, buf, C_WEEK_TEXT, fBold);
        }
        {
            int lineY = listTop + 44;
            int shown = 0;
            if (evMode) {
                for (i = 0; i < s->calEventsCount; i++) {
                    Fill(listX + 8, lineY + 6, 3, 3, C_GREEN);
                    TextClip(listX + 16, lineY, listW - 24, s->calEvents[i], C_BLACK, fSmall);
                    lineY += 16;
                    shown++;
                }
            } else {
                for (i = 0; i < s->calCount && shown < 14; i++) {
                    if (s->cal[i].year == Y && s->cal[i].month == M && s->cal[i].day == s->calSelectedDay) {
                        Fill(listX + 8, lineY + 6, 3, 3, C_GREEN);
                        TextClip(listX + 16, lineY, listW - 24, s->cal[i].text, C_BLACK, fSmall);
                        lineY += 16;
                        shown++;
                    }
                }
            }
            if (shown == 0) {
                TextClip(listX + 8, lineY, listW - 16,
                         evMode ? (s->calEventsLoading ? LS(S_LOADING, S_LOADING_EN)
                                                       : LS(S_NO_EVENTS, S_NO_EVENTS_EN))
                                : (s->calLoading ? LS(S_LOADING, S_LOADING_EN)
                                                 : LS(S_NO_EVENTS, S_NO_EVENTS_EN)),
                         C_GREY_TXT, fSmall);
            }
        }
    }

    /* подпись-легенда под сеткой */
    Fill(gridX, y + h - 30, 5, 5, C_GREEN);
    Text(gridX + 10, y + h - 34, LS(S_LEGEND_EVENTS, S_LEGEND_EVENTS_EN), C_GREY_TXT, fSmall);
}

static void DrawNewsPage(AmityState *s, int x, int y, int w, int h)
{
    int i;
    char buf[128];
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_NEWS, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_NEWS, S_NEWS_EN), C_WHITE, fBold);
    for (i = 0; i < s->newsCount && i < 6; i++) {
        int ry = y + 30 + i * 44;
        Fill(x + 8, ry, w - 16, 40, C_BAR_BG);
        HLine(x + 8, ry + 39, w - 16, C_FACE);
        TextClip(x + 12, ry + 5, w - 120, s->news[i].title, C_BLACK, fBold);
        sprintf(buf, "%s  %s", s->news[i].source, s->news[i].when);
        TextClip(x + 12, ry + 24, w - 24, buf, C_GREY_TXT, fSmall);
    }
    if (s->newsCount == 0) {
        TextCenter(x, w, y + 60, LS(S_NO_NEWS, S_NO_NEWS_EN), C_GREY_TXT, fBold);
    }
}

/* Заметки: холст 320x200 пикселей 1-в-1 (бит на пиксель из notes.c),
   справа кнопки «Очистить», «Отправить», «Назад» и статус. */
static void DrawNotesPage(AmityState *s, int x, int y, int w, int h)
{
    const unsigned char *bits = notes_bits();
    int px, py;
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_NOTE, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_NOTES_PAGE, S_NOTES_PAGE_EN), C_WHITE, fBold);

    /* холст в рамке: бумага белая, чернила тёмно-синие (в обеих темах) */
    Sunken(AMITY_NOTE_X - 2, AMITY_NOTE_Y - 2, AMITY_NOTE_W + 4, AMITY_NOTE_H + 4);
    Fill(AMITY_NOTE_X, AMITY_NOTE_Y, AMITY_NOTE_W, AMITY_NOTE_H, C_WHITE);
    for (py = 0; py < AMITY_NOTE_H; py++) {
        const unsigned char *brow = bits + py * (AMITY_NOTE_W / 8);
        unsigned int *row = sBits + (AMITY_NOTE_Y + py) * sW + AMITY_NOTE_X;
        for (px = 0; px < AMITY_NOTE_W; px++) {
            if (brow[px >> 3] & (0x80 >> (px & 7)))
                row[px] = Pix(C_NOTE_INK);
        }
    }

    /* кнопки в правой колонке */
    Panel(360, 160, 130, 30);
    TextCenter(360, 130, 168, LS(S_NOTES_CLEAR, S_NOTES_CLEAR_EN), C_BLACK, fBold);
    Panel(360, 200, 130, 30);
    TextCenter(360, 130, 208, LS(S_NOTES_SEND, S_NOTES_SEND_EN), C_BLACK, fBold);
    Panel(360, 330, 130, 30);
    TextCenter(360, 130, 338, LS(S_NOTES_BACK, S_NOTES_BACK_EN), C_BLACK, fBold);

    /* статус отправки: очередь, результат, либо автономный режим */
    {
        COLORREF col = C_GREY_TXT;
        const char *msg = 0;
        if (s->noteSending) {
            msg = LS(S_NOTES_SENDING, S_NOTES_SENDING_EN);
            col = C_AMBER;
        } else if (s->noteResult >= 0) {
            msg = (s->noteResult == 0) ? LS(S_NOTES_SENT, S_NOTES_SENT_EN)
                                       : LS(S_NOTES_SEND_ERROR, S_NOTES_SEND_ERROR_EN);
            col = (s->noteResult == 0) ? C_GREEN : C_RED;
        } else if (s->noteSavedTick &&
                   (DWORD)(GetTickCount() - s->noteSavedTick) < 3000) {
            msg = LS(S_NOTES_SAVED, S_NOTES_SAVED_EN);
            col = C_GREEN;
        } else if (!s->connected) {
            msg = LS(S_NOTES_OFFLINE, S_NOTES_OFFLINE_EN);
        }
        if (msg) TextClip(360, 250, 200, msg, col, fSmall);
        if (s->noteResult >= 0)
            TextClip(360, 268, 200, s->noteResultText, C_GREY_TXT, fTiny);
    }
    TextCenter(x, w, y + h - 28, LS(S_NOTES_HINT, S_NOTES_HINT_EN), C_GREY_TXT, fSmall);
}

/* ---------- детальные страницы (хост v105) ---------- */

/* Текст по реальному коду WMO (метеорологический стандарт): 0 — ясно,
   1 — преимущественно ясно, 2 — переменная облачность, 3 — пасмурно,
   45/48 — туман, 51..57 — морось, 61..67 — дождь, 71..77 — снег,
   80..86 — ливни/снежные заряды, 95/96/99 — гроза.  Вне таблицы — прочерк. */
static const char *WmoText(int wmo)
{
    if (wmo == 0) return LS(S_WMO_CLEAR, S_WMO_CLEAR_EN);
    if (wmo == 1) return LS(S_WMO_MOSTLY, S_WMO_MOSTLY_EN);
    if (wmo == 2) return LS(S_WMO_PARTLY, S_WMO_PARTLY_EN);
    if (wmo == 3) return LS(S_WMO_OVERCAST, S_WMO_OVERCAST_EN);
    if (wmo == 45 || wmo == 48) return LS(S_WMO_FOG, S_WMO_FOG_EN);
    if (wmo >= 51 && wmo <= 57) return LS(S_WMO_DRIZZLE, S_WMO_DRIZZLE_EN);
    if (wmo >= 61 && wmo <= 67) return LS(S_WMO_RAIN, S_WMO_RAIN_EN);
    if (wmo >= 71 && wmo <= 77) return LS(S_WMO_SNOW, S_WMO_SNOW_EN);
    if (wmo >= 80 && wmo <= 86) return LS(S_WMO_SHOWERS, S_WMO_SHOWERS_EN);
    if (wmo == 95 || wmo == 96 || wmo == 99)
        return LS(S_WMO_THUNDER, S_WMO_THUNDER_EN);
    return "-";
}

/* Прогноз по часам: два дня (сегодня/завтра) x 4 слота (0/6/12/18 ч).
   Тап по карточке погоды на главной; назад — кнопкой внизу справа. */
static void DrawWxPage(AmityState *s, int x, int y, int w, int h)
{
    int day, col;
    char buf[48];
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_SUN, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_WX_FORECAST, S_WX_FORECAST_EN), C_WHITE, fBold);

    for (day = 0; day < 2; day++) {
        int dy = y + 30 + day * 98;
        Text(x + 10, dy, day == 0 ? LS(S_WX_TODAY, S_WX_TODAY_EN)
                                   : LS(S_WX_TOMORROW, S_WX_TOMORROW_EN),
             C_WEEK_TEXT, fBold);
        for (col = 0; col < 4; col++) {
            int slotW = (w - 24 - 3 * 4) / 4;
            int cx = x + 12 + col * (slotW + 4);
            int cy = dy + 20;
            Panel(cx, cy, slotW, 62);
            if (s->wxDetailValid) {
                int idx = day * 4 + col;
                const AmityWxSlot *sl = &s->wxSlots[idx];
                if (sl->valid) {
                    sprintf(buf, "%02d:00", sl->hour);
                    Text(cx + 6, cy + 4, buf, C_BLACK, fSmall);
                    sprintf(buf, "%+d\xb0", sl->tempC);
                    Text(cx + 6, cy + 18, buf, C_INK, fBold);
                    TextClip(cx + 6, cy + 40, slotW - 12, WmoText(sl->wmo),
                             C_GREY_TXT, fTiny);
                } else {
                    Text(cx + 6, cy + 24, "-", C_GREY_TXT, fBold);
                }
            } else {
                Text(cx + 6, cy + 24, s->wxDetailLoading ? LS(S_LOADING, S_LOADING_EN)
                                                         : "-", C_GREY_TXT, fBold);
            }
        }
    }

    /* кнопка «Назад» внизу справа, как на страницах заметок и файлов */
    Panel(x + w - 120, y + h - 36, 108, 28);
    TextCenter(x + w - 120, 108, y + h - 32, LS(S_NOTES_BACK, S_NOTES_BACK_EN),
               C_BLACK, fBold);
}

/* Чтение новости по страницам: NEWS_OPEN -> NEWS_TEXT_BEGIN/LINE/END.
   Слева внизу «Назад», справа «<» «>» и счётчик страниц. */
static void DrawNewsReaderPage(AmityState *s, int x, int y, int w, int h)
{
    int i;
    char buf[48];
    int hasText = (s->newsReaderPages > 0);
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_NEWS, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_NEWS_READER, S_NEWS_READER_EN), C_WHITE, fBold);

    /* заголовок новости: копия с момента открытия, чтобы обновлённая лента
       (NEWS_END) не подменила статью под читателем */
    {
        const char *title = s->newsReaderTitle[0]
            ? s->newsReaderTitle
            : (s->newsReaderRow >= 0 && s->newsReaderRow < s->newsCount
               ? s->news[s->newsReaderRow].title : "");
        if (title[0])
            TextClip(x + 10, y + 26, w - 20, title, C_BLACK, fBold);
    }

    /* подпись вида текста и номер страницы */
    if (hasText) {
        const char *kind = (s->newsReaderKind == 2) ? LS(S_NEWS_FULL, S_NEWS_FULL_EN)
                         : (s->newsReaderKind == 1) ? LS(S_NEWS_SUMMARY, S_NEWS_SUMMARY_EN)
                         : LS(S_NEWS_NONE, S_NEWS_NONE_EN);
        sprintf(buf, "%s  %d/%d", kind, s->newsReaderPage, s->newsReaderPages);
        TextClip(x + 10, y + 44, w - 20, buf, C_GREY_TXT, fTiny);
    } else if (s->newsReaderLoading) {
        TextClip(x + 10, y + 44, w - 20, LS(S_LOADING, S_LOADING_EN), C_GREY_TXT, fTiny);
    } else {
        TextClip(x + 10, y + 44, w - 20, LS(S_NEWS_UNAVAILABLE, S_NEWS_UNAVAILABLE_EN),
                 C_GREY_TXT, fTiny);
    }

    /* текст: до 12 строк по 76 символов */
    if (hasText) {
        for (i = 0; i < s->newsReaderCount && i < AMITY_MAX_NEWS_TEXT; i++)
            TextClip(x + 10, y + 62 + i * 16, w - 20, s->newsReaderLines[i],
                     C_BLACK, fSmall);
    } else {
        TextCenter(x, w, y + h / 2, s->newsReaderLoading ? LS(S_LOADING, S_LOADING_EN)
                                                         : LS(S_NEWS_UNAVAILABLE, S_NEWS_UNAVAILABLE_EN),
                   C_GREY_TXT, fBold);
    }

    /* кнопки: «Назад» слева, «<» «>» справа */
    Panel(x + 8, y + h - 36, 108, 28);
    TextCenter(x + 8, 108, y + h - 32, LS(S_NOTES_BACK, S_NOTES_BACK_EN), C_BLACK, fBold);
    CtrlButton(x + w - 136, y + h - 36, 56, 28, hasText && s->newsReaderPage > 1);
    TextCenter(x + w - 136, 56, y + h - 32, "<", C_BLACK, fBold);
    CtrlButton(x + w - 72, y + h - 36, 56, 28,
               hasText && s->newsReaderPage < s->newsReaderPages);
    TextCenter(x + w - 72, 56, y + h - 32, ">", C_BLACK, fBold);
}

/* Редактор будильника: правка живёт в alarmEdit*, применяется по «Сохранить»
   (escrow), ALARM_SET уходит хосту при DETAILS|1.  Слева от времени столбец
   часов, справа — минут, под временем тумблер вкл/выкл и статус синхронизации,
   внизу «Отмена» и «Сохранить». */
static void DrawAlarmEditPage(AmityState *s, int x, int y, int w, int h)
{
    char buf[48];
    const char *state = 0;
    COLORREF stateCol = C_GREY_TXT;
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_ALARM, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_ALARM, S_ALARM_EN), C_WHITE, fBold);

    /* время крупно по центру */
    FmtTime(buf, s->alarmEditHour, s->alarmEditMin);
    TextCenter(x, w, y + 36, buf, C_INK, fBig);

    /* слева: часы, справа: минуты; кнопки 56px с понятными короткими
       подписями (русский «Ч +»/«Ч -» и «Мин +»/«Мин -», English H/M) */
    Panel(x + 120, y + 36, 56, 28);
    TextCenter(x + 120, 56, y + 42, LS(S_ALARM_H_PLUS, S_ALARM_H_PLUS_EN),
               C_BLACK, fBold);
    Panel(x + 120, y + 72, 56, 28);
    TextCenter(x + 120, 56, y + 78, LS(S_ALARM_H_MINUS, S_ALARM_H_MINUS_EN),
               C_BLACK, fBold);
    Panel(x + w - 176, y + 36, 56, 28);
    TextCenter(x + w - 176, 56, y + 42, LS(S_ALARM_M_PLUS, S_ALARM_M_PLUS_EN),
               C_BLACK, fBold);
    Panel(x + w - 176, y + 72, 56, 28);
    TextCenter(x + w - 176, 56, y + 78, LS(S_ALARM_M_MINUS, S_ALARM_M_MINUS_EN),
               C_BLACK, fBold);

    /* тумблер вкл/выкл */
    if (s->alarmEditEnabled)
        Sunken(x + 240, y + 104, 144, 30);
    else
        Panel(x + 240, y + 104, 144, 30);
    TextCenter(x + 240, 144, y + 111,
               s->alarmEditEnabled ? LS(S_ALARM_ENABLED, S_ALARM_ENABLED_EN)
                                   : LS(S_ALARM_DISABLED, S_ALARM_DISABLED_EN),
               C_BLACK, fBold);

    /* статус синхронизации */
    if (s->alarmSyncState == 2) {
        state = LS(S_ALARM_SYNCING, S_ALARM_SYNCING_EN);
        stateCol = C_AMBER;
    } else if (s->alarmSyncState == 0) {
        state = LS(S_ALARM_SYNC_OK, S_ALARM_SYNC_OK_EN);
        stateCol = C_GREEN;
    } else if (s->alarmSyncState == 1) {
        state = LS(S_ALARM_SYNC_ERROR, S_ALARM_SYNC_ERROR_EN);
        stateCol = C_RED;
    } else if (s->alarmEditActive) {
        state = LS(S_ALARM_LOCAL, S_ALARM_LOCAL_EN);
        stateCol = C_GREY_TXT;
    }
    if (state) TextClip(x + 12, y + 112, w - 24, state, stateCol, fSmall);

    /* подсказка про ввод цифрами */
    TextClip(x + 12, y + h - 64, w - 24, LS(S_ALARM_EDIT_HINT, S_ALARM_EDIT_HINT_EN),
             C_GREY_TXT, fTiny);

    /* внизу: «Отмена» и «Сохранить» */
    Panel(x + 16, y + h - 36, 140, 28);
    TextCenter(x + 16, 140, y + h - 32, LS(S_ALARM_CANCEL, S_ALARM_CANCEL_EN),
               C_BLACK, fBold);
    Panel(x + w - 156, y + h - 36, 140, 28);
    TextCenter(x + w - 156, 140, y + h - 32, LS(S_ALARM_SAVE, S_ALARM_SAVE_EN),
               C_BLACK, fBold);
}

static void DrawSystemPage(AmityState *s, int x, int y, int w, int h)
{
    char buf[160];
    int colL = x + 12;
    int colR = x + w / 2 + 8;
    int ly, ry, uptimeH, uptimeM;
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_SYSTEM, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_SYSTEM, S_SYSTEM_EN), C_WHITE, fBold);

    /* левая колонка: адреса и версии */
    Text(colL, y + 30, LS(S_CONNECTION, S_CONNECTION_EN), C_WEEK_TEXT, fBold);
    Text(colL, y + 46, s->connected ? LS(S_CONNECTED, S_CONNECTED_EN)
                     : (s->searching ? LS(S_SEARCHING, S_SEARCHING_EN)
                                     : LS(S_DISCONNECTED, S_DISCONNECTED_EN)),
         s->connected ? C_GREEN : (s->searching ? C_AMBER : C_RED), fBold);
    ly = y + 68;
    sprintf(buf, "%s: %s", LS(S_HOST, S_HOST_EN), s->hostName[0] ? s->hostName : "-");
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    sprintf(buf, "%s: %s", LS(S_HOST_ADDR, S_HOST_ADDR_EN), s->hostAddr[0] ? s->hostAddr : "-");
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    sprintf(buf, "%s: %s", LS(S_TABLET_IP, S_TABLET_IP_EN), s->localAddr[0] ? s->localAddr : "-");
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    sprintf(buf, "%s: 47891", LS(S_SRV_PORT, S_SRV_PORT_EN));
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    sprintf(buf, "%s: %d.%02d", LS(S_CLIENT_VERSION, S_CLIENT_VERSION_EN),
            s->clientVersion / 100, s->clientVersion % 100);
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    sprintf(buf, "%s: 1", LS(S_PROTOCOL_VERSION, S_PROTOCOL_VERSION_EN));
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    uptimeH = (int)(s->uptimeSec / 3600);
    uptimeM = (int)((s->uptimeSec / 60) % 60);
    sprintf(buf, "%s: %d:%02d", LS(S_UPTIME, S_UPTIME_EN), uptimeH, uptimeM);
    Text(colL, ly, buf, C_BLACK, fSmall); ly += 16;
    sprintf(buf, "%s: %s", LS(S_LINK_STATE, S_LINK_STATE_EN),
            s->connected ? LS(S_LINK_ACTIVE, S_LINK_ACTIVE_EN)
                         : LS(S_LINK_IDLE, S_LINK_IDLE_EN));
    Text(colL, ly, buf, s->connected ? C_BLACK : C_GREY_TXT, fSmall);
    ly += 16;
    /* Автозагрузка: полоса-тумблер.  Показывает фактическое состояние
       (HKCU\...\Run), переключается только нажатием. */
    {
        int tw = 216;
        if (s->autostartOn)
            Sunken(colL, ly, tw, 20);
        else
            Panel(colL, ly, tw, 20);
        sprintf(buf, "%s: %s", LS(S_AUTOSTART, S_AUTOSTART_EN),
                s->autostartOn ? LS(S_AUTOSTART_ON, S_AUTOSTART_ON_EN)
                              : LS(S_AUTOSTART_OFF, S_AUTOSTART_OFF_EN));
        Text(colL + 4, ly + 4, buf, C_BLACK, fSmall);
        ly += 20;
    }
    /* Язык интерфейса: тумблер «русский / English».  Название языка —
       самоназвание, узнаваемое в обеих темах. */
    {
        int tw = 216;
        ly += 4;
        if (s->lang)
            Sunken(colL, ly, tw, 20);
        else
            Panel(colL, ly, tw, 20);
        sprintf(buf, "%s: %s", LS(S_LANG, S_LANG_EN),
                s->lang ? S_LANG_ENGLISH : S_LANG_RU);
        Text(colL + 4, ly + 4, buf, C_BLACK, fSmall);
        ly += 20;
    }
    /* Тема: светлая / тёмная. */
    {
        int tw = 216;
        ly += 4;
        if (s->theme)
            Sunken(colL, ly, tw, 20);
        else
            Panel(colL, ly, tw, 20);
        sprintf(buf, "%s: %s", LS(S_THEME, S_THEME_EN),
                s->theme ? LS(S_THEME_DARK, S_THEME_DARK_EN)
                         : LS(S_THEME_LIGHT, S_THEME_LIGHT_EN));
        Text(colL + 4, ly + 4, buf, C_BLACK, fSmall);
        ly += 20;
    }

    /* разделитель колонок */
    VLine(x + w / 2 - 2, y + 30, h - 96, C_SHADOW);
    VLine(x + w / 2 - 1, y + 30, h - 96, C_LIGHT);

    /* правая колонка: диагностика */
    Text(colR, y + 30, LS(S_DIAGNOSTICS, S_DIAGNOSTICS_EN), C_WEEK_TEXT, fBold);
    ry = y + 52;
    sprintf(buf, "%s: %s", LS(S_SYNC_MODE, S_SYNC_MODE_EN),
            s->syncTime ? LS(S_SYNC_NET, S_SYNC_NET_EN) : LS(S_SYNC_LOCAL, S_SYNC_LOCAL_EN));
    Text(colR, ry, buf, s->syncTime ? C_BLACK : C_GREY_TXT, fSmall); ry += 16;
    if (s->syncTime) {
        sprintf(buf, "%s: %lu %s", LS(S_SYNC_AGE, S_SYNC_AGE_EN),
                s->lastSyncSec, LS(S_SEC_AGO, S_SEC_AGO_EN));
        Text(colR, ry, buf, C_BLACK, fSmall);
    } else {
        sprintf(buf, "%s: %s", LS(S_SYNC_AGE, S_SYNC_AGE_EN), LS(S_NEVER, S_NEVER_EN));
        Text(colR, ry, buf, C_GREY_TXT, fSmall);
    }
    ry += 16;
    if (s->connected && s->latencyMs >= 0) {
        sprintf(buf, "%s: %d %s", LS(S_LATENCY, S_LATENCY_EN), s->latencyMs,
                LS(S_MS, S_MS_EN));
        Text(colR, ry, buf, C_BLACK, fSmall);
    } else {
        sprintf(buf, "%s: -", LS(S_LATENCY, S_LATENCY_EN));
        Text(colR, ry, buf, C_GREY_TXT, fSmall);
    }
    ry += 16;
    sprintf(buf, "%s: %d / %d", LS(S_PACKETS, S_PACKETS_EN), s->packetsIn, s->packetsOut);
    Text(colR, ry, buf, C_BLACK, fSmall); ry += 16;
    if (s->alarmEnabled) {
        sprintf(buf, "%s: %02d:%02d", LS(S_ALARM, S_ALARM_EN), s->alarmHour, s->alarmMin);
        Text(colR, ry, buf, C_BLACK, fSmall);
    } else {
        sprintf(buf, "%s: -", LS(S_ALARM, S_ALARM_EN));
        Text(colR, ry, buf, C_GREY_TXT, fSmall);
    }
    ry += 16;
    sprintf(buf, "%s: %d", LS(S_MACROS_CNT, S_MACROS_CNT_EN), s->macroCount);
    Text(colR, ry, buf, C_BLACK, fSmall); ry += 20;
    Text(colR, ry, LS(S_LAST_ERROR, S_LAST_ERROR_EN), C_BLACK, fSmall); ry += 16;
    TextClip(colR, ry, x + w - 14 - colR, s->lastError[0] ? s->lastError
                                                          : LS(S_NO_ERROR, S_NO_ERROR_EN),
             s->lastError[0] ? C_RED : C_GREY_TXT, fSmall);

    /* нижняя полоса: подсказка о работе без связи и кнопка проверки */
    {
        int barY = y + h - 44;
        Fill(x + 2, barY, w - 4, 42, C_FACE);
        HLine(x + 2, barY, w - 4, C_SHADOW);
        HLine(x + 2, barY + 1, w - 4, C_LIGHT);
        TextClip(colL, barY + 6, w - 180, LS(S_HINT_OFFLINE, S_HINT_OFFLINE_EN),
                 C_GREY_TXT, fSmall);
        Panel(x + w - 140, barY + 9, 128, 24);
        TextCenter(x + w - 140, 128, barY + 13, LS(S_PING, S_PING_EN), C_BLACK, fBold);
    }
}

/* ---------- передача файлов и обновлений (хост v103) ---------- */

/* Карточка содержимого страницы «Файлы»: рамка и светлый фон. */
static void FilesCard(void)
{
    Sunken(16, 122, 608, 196);
    Fill(18, 124, 604, 192, C_BAR_BG);
}

/* Страница «Файлы»: одно действие за раз (ядро передачи односеансное).
   Приоритет видов: идёт передача -> ждём разрешения ПК -> входящее
   предложение -> ошибка -> результат -> простой. */
static void DrawFilesPage(AmityState *s, int x, int y, int w, int h)
{
    char buf[160];
    Panel(x, y, w, h);
    HeaderBar(x + 2, y + 2, w - 4, 20);
    Blit(AMITY_IMG_DISC, x + 6, y + 4);
    Text(x + 26, y + 4, LS(S_FILES, S_FILES_EN), C_WHITE, fBold);

    /* нижняя полоса: откат доступен только под загрузчиком; назад — всегда */
    if (s->updRollback) {
        Panel(16, 366, 140, 26);
        TextCenter(16, 140, 370, LS(S_FILES_ROLLBACK, S_FILES_ROLLBACK_EN), C_BLACK, fBold);
    }
    Panel(548, 366, 72, 26);
    TextCenter(548, 72, 370, LS(S_FILES_BACK, S_FILES_BACK_EN), C_BLACK, fBold);

    if (!s->filesOn) {
        /* хост не согласовал FILES|1: передача недоступна */
        FilesCard();
        TextClip(24, 160, 592, LS(S_FILES_NO_SUPPORT, S_FILES_NO_SUPPORT_EN),
                 C_GREY_TXT, fBold);
        return;
    }

    if (s->ftBusy) {
        /* идёт приём/отправка: короткий статус ядра и полоса прогресса */
        const char *what = (s->ftState == AMITY_FT_UI_PUT)
                               ? LS(S_FILES_UPLOADING, S_FILES_UPLOADING_EN)
                               : LS(S_FILES_DOWNLOADING, S_FILES_DOWNLOADING_EN);
        const char *name = (s->ftState == AMITY_FT_UI_PUT)
                               ? s->putName : s->offerName;
        FilesCard();
        sprintf(buf, "%s: %s", what, name[0] ? name : "");
        TextClip(24, 132, 592, buf, C_BLACK, fTitle);
        if (s->ftStatus[0])
            TextClip(24, 156, 592, s->ftStatus, C_AMBER, fBold);
        {
            unsigned long pct = 0, tot = s->ftTotal;
            int barX = 40, barY = 200, barW = 540, barH = 14, fw;
            if (tot > 0) {
                pct = s->ftDone * 100 / tot;
                if (pct > 100) pct = 100;
            }
            fw = (int)(barW * pct / 100);
            Fill(barX, barY, barW, barH, C_BAR_BG);
            Fill(barX, barY, fw, barH, C_BAR_FILL);
            HLine(barX, barY, barW, C_SHADOW);
            HLine(barX, barY + barH - 1, barW, C_LIGHT);
            VLine(barX, barY, barH, C_SHADOW);
            VLine(barX + barW - 1, barY, barH, C_LIGHT);
            sprintf(buf, "%lu%%", pct);
            TextRight(barX + barW - 4, barY + barH + 2, buf, C_BLACK, fTiny);
        }
        Panel(232, 330, 176, 30);
        TextCenter(232, 176, 334, LS(S_FILES_CANCEL, S_FILES_CANCEL_EN), C_BLACK, fBold);
        return;
    }

    if (s->putPending) {
        /* предложили файл, ждём FILE_UPLOAD от ПК */
        FilesCard();
        sprintf(buf, "%s: %s", LS(S_FILES_UPLOADING, S_FILES_UPLOADING_EN), s->putName);
        TextClip(24, 132, 592, buf, C_BLACK, fTitle);
        TextClip(24, 160, 592, LS(S_FILES_WAIT_OK, S_FILES_WAIT_OK_EN), C_AMBER, fBold);
        Panel(232, 330, 176, 30);
        TextCenter(232, 176, 334, LS(S_FILES_CANCEL, S_FILES_CANCEL_EN), C_BLACK, fBold);
        return;
    }

    if (s->putDone) {
        /* ПК прислал итог отправки FILE_SEND (FILE_RESULT) */
        const char *msg = LS(S_FILES_PUT_OK, S_FILES_PUT_OK_EN);
        COLORREF col = C_GREEN;
        if (s->putResult == 1) { msg = LS(S_FILES_PUT_ERROR, S_FILES_PUT_ERROR_EN); col = C_RED; }
        else if (s->putResult == 2) { msg = LS(S_FILES_PUT_DECLINED, S_FILES_PUT_DECLINED_EN); col = C_RED; }
        FilesCard();
        TextClip(24, 130, 592, msg, col, fTitle);
        TextClip(24, 154, 592, s->putName, C_BLACK, fSmall);
        if (s->putResultText[0])
            TextClip(24, 176, 592, s->putResultText, C_GREY_TXT, fSmall);
        Panel(232, 330, 176, 30);
        TextCenter(232, 176, 334, LS(S_FILES_UPLOAD, S_FILES_UPLOAD_EN), C_BLACK, fBold);
        return;
    }

    if (s->ftState == AMITY_FT_UI_ERROR) {
        /* сеанс упал: текст ошибки поверх предложения; можно продолжить
           с проверенного места (предложение и токен хоста сохранены) */
        int canRetry = (s->offerToken[0] || s->putPath[0]);
        FilesCard();
        TextClip(24, 130, 592, LS(S_FILES_ERROR, S_FILES_ERROR_EN), C_RED, fTitle);
        TextClip(24, 156, 592, s->ftError[0] ? s->ftError : LS(S_FILES_ERROR, S_FILES_ERROR_EN),
                 C_GREY_TXT, fSmall);
        if (canRetry) {
            Panel(196, 330, 120, 30);
            TextCenter(196, 120, 334, LS(S_FILES_RETRY, S_FILES_RETRY_EN), C_BLACK, fBold);
            if (s->offerToken[0]) {
                Panel(324, 330, 120, 30);
                TextCenter(324, 120, 334, LS(S_FILES_DECLINE, S_FILES_DECLINE_EN), C_BLACK, fBold);
            } else {
                Panel(324, 330, 120, 30);
                TextCenter(324, 120, 334, LS(S_FILES_CANCEL, S_FILES_CANCEL_EN), C_BLACK, fBold);
            }
        } else {
            Panel(232, 330, 176, 30);
            TextCenter(232, 176, 334, LS(S_FILES_CANCEL, S_FILES_CANCEL_EN), C_BLACK, fBold);
        }
        return;
    }

    if (s->offerToken[0]) {
        /* входящее предложение FILE_OFFER: решение пользователя */
        const char *kind = (s->offerKind == AMITY_OFFER_KIND_UPDATE)
                               ? LS(S_FILES_IN_UPDATE, S_FILES_IN_UPDATE_EN)
                               : LS(S_FILES_IN_FILE, S_FILES_IN_FILE_EN);
        FilesCard();
        TextClip(24, 130, 592, kind, C_WEEK_TEXT, fBold);
        TextClip(24, 152, 592, s->offerName, C_BLACK, fTitle);
        sprintf(buf, "%s: %lu %s", LS(S_FILES_SIZE, S_FILES_SIZE_EN), s->offerSize,
                LS(S_FILES_BYTES, S_FILES_BYTES_EN));
        Text(24, 176, buf, C_BLACK, fSmall);
        sprintf(buf, "%s: %s", LS(S_FILES_SHA, S_FILES_SHA_EN), s->offerSha);
        TextClip(24, 196, 592, buf, C_GREY_TXT, fTiny);
        Panel(196, 330, 120, 30);
        TextCenter(196, 120, 334, LS(S_FILES_ACCEPT, S_FILES_ACCEPT_EN), C_BLACK, fBold);
        Panel(324, 330, 120, 30);
        TextCenter(324, 120, 334, LS(S_FILES_DECLINE, S_FILES_DECLINE_EN), C_BLACK, fBold);
        return;
    }

    if (s->ftState == AMITY_FT_UI_DONE) {
        FilesCard();
        if (s->putToken[0] && !s->putDone) {
            /* данные ушли, ждём итог FILE_RESULT от ПК */
            TextClip(24, 130, 592, LS(S_FILES_WAIT_OK, S_FILES_WAIT_OK_EN), C_AMBER, fTitle);
            TextClip(24, 154, 592, s->putName, C_BLACK, fSmall);
            Panel(232, 330, 176, 30);
            TextCenter(232, 176, 334, LS(S_FILES_UPLOAD, S_FILES_UPLOAD_EN), C_BLACK, fBold);
            return;
        }
        if (s->offerKind == AMITY_OFFER_KIND_UPDATE && s->updReady) {
            /* пакет обновления скачан и проверен: версии и «Установить» */
            TextClip(24, 130, 592, LS(S_FILES_UPDATE_READY, S_FILES_UPDATE_READY_EN),
                     C_GREEN, fTitle);
            if (s->updVersion > 0) {
                sprintf(buf, LS(S_FILES_VERSIONS, S_FILES_VERSIONS_EN),
                        s->clientVersion, s->updVersion);
                Text(24, 154, buf, C_BLACK, fBold);
            } else {
                sprintf(buf, LS(S_FILES_CUR_VER, S_FILES_CUR_VER_EN), s->clientVersion);
                Text(24, 154, buf, C_BLACK, fBold);
            }
            TextClip(24, 178, 592, s->offerName, C_GREY_TXT, fSmall);
            Panel(196, 330, 120, 30);
            TextCenter(196, 120, 334, LS(S_FILES_INSTALL, S_FILES_INSTALL_EN), C_BLACK, fBold);
            Panel(324, 330, 120, 30);
            TextCenter(324, 120, 334, LS(S_FILES_UPLOAD, S_FILES_UPLOAD_EN), C_BLACK, fBold);
        } else {
            /* обычный файл принят и проверен */
            TextClip(24, 130, 592, LS(S_FILES_GET_OK, S_FILES_GET_OK_EN), C_GREEN, fTitle);
            TextClip(24, 152, 592, LS(S_FILES_SAVED_INBOX, S_FILES_SAVED_INBOX_EN),
                     C_BLACK, fBold);
            TextClip(24, 172, 592, s->ftResultPath, C_GREY_TXT, fSmall);
            Panel(232, 330, 176, 30);
            TextCenter(232, 176, 334, LS(S_FILES_UPLOAD, S_FILES_UPLOAD_EN), C_BLACK, fBold);
        }
        return;
    }

    /* простой: ничего не происходит, можно предложить файл */
    FilesCard();
    TextClip(24, 156, 592, LS(S_FILES_IDLE, S_FILES_IDLE_EN), C_GREY_TXT, fBold);
    Panel(232, 330, 176, 30);
    TextCenter(232, 176, 334, LS(S_FILES_UPLOAD, S_FILES_UPLOAD_EN), C_BLACK, fBold);
}

static void DrawNav(AmityState *s, int y)
{
    int i;
    const char *labels[4] = { LS(S_NAV_HOME, S_NAV_HOME_EN),
                              LS(S_NAV_NEWS, S_NAV_NEWS_EN),
                              LS(S_NAV_SYSTEM, S_NAV_SYSTEM_EN),
                              LS(S_NAV_CALENDAR, S_NAV_CALENDAR_EN) };
    int icons[4] = { AMITY_IMG_HOME, AMITY_IMG_NEWS, AMITY_IMG_SYSTEM, AMITY_IMG_CAL };
    int tw = (sW - 16 - 3 * 4) / 4;
    for (i = 0; i < 4; i++) {
        int x = 8 + i * (tw + 4);
        if (s->page == i) {
            Fill(x, y, tw, 38, C_BLUE_FACE);
            Dither(x, y, tw, 38, C_BLUE_FACE, C_HDR_TOP);
            Bevel(x, y, tw, 38, 0);
        } else {
            Panel(x, y, tw, 38);
        }
        Blit(icons[i], x + tw / 2 - 8, y + 4);
        TextCenter(x, tw, y + 22, labels[i], C_BLACK, fBold);
    }
}

static void DrawStatus(AmityState *s)
{
    char buf[96];
    COLORREF dot;
    const char *label;
    Panel(0, 466, sW, 14);
    if (s->connected) {
        label = LS(S_CONNECTED, S_CONNECTED_EN);
        dot = C_GREEN;
    } else if (s->searching) {
        label = LS(S_SEARCHING, S_SEARCHING_EN);
        dot = C_AMBER;
    } else {
        label = LS(S_AUTO_MODE, S_AUTO_MODE_EN);
        dot = C_RED;
    }
    /* светодиод состояния: 7x7 с бликом, как в классических панелях задач */
    Fill(6, 470, 7, 7, C_SHADOW);
    Fill(7, 469, 5, 5, dot);
    Fill(7, 469, 2, 1, C_LIGHT);
    Text(18, 467, label, C_BLACK, fTiny);
    sprintf(buf, "%s  %s", s->syncTime ? LS(S_STATUS_SYNC, S_STATUS_SYNC_EN)
                                       : LS(S_STATUS_LOCAL, S_STATUS_LOCAL_EN),
            s->localAddr[0] ? s->localAddr : "");
    TextRight(sW - 6, 467, buf, C_GREY_TXT, fTiny);
}

static void DrawAlarmOverlay(AmityState *s)
{
    int x = 120, y = 150, w = 400, h = 170;
    DimRect(0, 0, sW, sH);
    Fill(x, y, w, h, C_SILVER);
    Bevel(x, y, w, h, 1);
    Fill(x + 2, y + 2, w - 4, 20, C_RED);
    Blit(AMITY_IMG_ALARM, x + 5, y + 4);
    Text(x + 24, y + 4, LS(S_ALARM_RING, S_ALARM_RING_EN), C_WHITE, fHead);
    DrawClock(x + w / 2, y + 32, AMITY_IMG_DIG_SM_FIRST, s->alarmHour, s->alarmMin);
    Panel(x + 40, y + h - 44, 150, 28);
    TextCenter(x + 40, 150, y + h - 40, LS(S_ALARM_SNOOZE, S_ALARM_SNOOZE_EN), C_BLACK, fBold);
    Panel(x + w - 190, y + h - 44, 150, 28);
    TextCenter(x + w - 190, 150, y + h - 40, LS(S_ALARM_STOP, S_ALARM_STOP_EN), C_BLACK, fBold);
}

/* ---------- разметка интерактивных зон ---------- */
#ifdef AMITY_DEBUG
void amity_debug_glyphs(HDC targetDc)
{
    int i;
    Fill(0, 0, sW, sH, C_LIGHT);
    for (i = 0; i < 10; i++) {
        int x = 10 + (i % 5) * 100;
        int y = 20 + (i / 5) * 130;
        Blit(AMITY_IMG_DIG_BIG_FIRST + i, x, y);
    }
    BitBlt(targetDc, 0, 0, sW, sH, sDc, 0, 0, SRCCOPY);
}
#endif

typedef struct {
    RECT nav[4];
    RECT macroBtn[6];
    RECT alarmStop, alarmSnooze;
    RECT calPrev, calNext, ping;
    RECT calDay[42];
    RECT calEvPrev, calEvNext;      /* листание событий дня (хост v102) */
    RECT notesBtn;                  /* кнопка «Заметки» на баннере */
    RECT filesBtn;                  /* кнопка «Файлы» на баннере (хост v103) */
    RECT notesCanvas, notesClear, notesSend, notesBack;
    RECT nowPrev, nowToggle, nowNext, nowSeek;
    RECT autostartBtn;              /* тумблер автозагрузки (Система) */
    RECT langBtn, themeBtn;         /* язык и тема (Система) */
    RECT filesAccept, filesDecline, filesCancel, filesRetry, filesUpload;
    RECT filesInstall, filesRollback, filesBack;
    /* детальные страницы (хост v105) */
    RECT wxCard, clockCard;         /* карточки главной: вход в прогноз и редактор */
    RECT newsRow[6];                /* строки ленты: вход в чтение новости */
    RECT wxDetailBack;              /* назад с прогноза по часам */
    RECT newsReaderBack, newsReaderPrev, newsReaderNext;
    RECT alarmEditHPlus, alarmEditHMinus, alarmEditMPlus, alarmEditMMinus;
    RECT alarmEditToggle, alarmEditBack, alarmEditSave;
} AmityLayout;

static void Layout(AmityState *s, AmityLayout *l)
{
    int i;
    int tw = (sW - 16 - 3 * 4) / 4;
    int cw, ch, x, y;
    int listX, listTop;
    int bx, by, bw, bh;
    for (i = 0; i < 4; i++) {
        l->nav[i].left = 8 + i * (tw + 4);
        l->nav[i].top = 424;
        l->nav[i].right = l->nav[i].left + tw;
        l->nav[i].bottom = 462;
    }
    cw = (624 - 8) / 3;
    ch = (144 - 4) / 2;
    for (i = 0; i < 6; i++) {
        /* Вся плитка целиком, а не только квадрат с иконкой: стилусом трудно
           попадать в 46 пикселей, а подпись занимает половину плитки. */
        x = 8 + (i % 3) * (cw + 4);
        y = 204 + (i / 3) * (ch + 4);
        l->macroBtn[i].left = x;
        l->macroBtn[i].top = y;
        l->macroBtn[i].right = x + cw;
        l->macroBtn[i].bottom = y + ch;
    }
    SetRect(&l->alarmSnooze, 160, 276, 310, 304);
    SetRect(&l->alarmStop, 330, 276, 480, 304);
    SetRect(&l->calPrev, 570, 96, 594, 112);
    SetRect(&l->calNext, 598, 96, 622, 112);
    SetRect(&l->ping, 492, 385, 620, 409);
    for (i = 0; i < 42; i++) {
        x = 18 + (i % 7) * 50;
        y = 148 + (i / 7) * 30;
        SetRect(&l->calDay[i], x, y, x + 48, y + 28);
    }

    /* события дня (хост v102): стрелки на шапке списка, как у месяца */
    listX = 8 + 10 + 7 * 50 + 12;
    listTop = (92 + 56) - 18;
    SetRect(&l->calEvPrev, listX + 240 - 52, listTop + 2, listX + 240 - 28, listTop + 18);
    SetRect(&l->calEvNext, listX + 240 - 24, listTop + 2, listX + 240, listTop + 18);

    /* кнопка «Заметки» на баннере */
    SetRect(&l->notesBtn, 168, 62, 272, 82);
    /* кнопка «Файлы» на баннере: правее «Заметок», чистая полоса баннера */
    SetRect(&l->filesBtn, 320, 62, 420, 82);
    /* страница заметок */
    SetRect(&l->notesCanvas, AMITY_NOTE_X, AMITY_NOTE_Y,
            AMITY_NOTE_X + AMITY_NOTE_W, AMITY_NOTE_Y + AMITY_NOTE_H);
    SetRect(&l->notesClear, 360, 160, 490, 190);
    SetRect(&l->notesSend, 360, 200, 490, 230);
    SetRect(&l->notesBack, 360, 330, 490, 360);

    /* панель «Сейчас играет»: кнопки и полоса перемотки */
    bw = 30; bh = 26; by = 352 + (68 - bh) / 2;
    bx = 8 + 624 - 3 * (bw + 3) - 4;
    SetRect(&l->nowPrev, bx, by, bx + bw, by + bh);
    SetRect(&l->nowToggle, bx + bw + 3, by, bx + bw + 3 + bw, by + bh);
    SetRect(&l->nowNext, bx + 2 * (bw + 3), by, bx + 2 * (bw + 3) + bw, by + bh);
    SetRect(&l->nowSeek, AMITY_NOW_BAR_X, AMITY_NOW_BAR_Y,
            AMITY_NOW_BAR_X + AMITY_NOW_BAR_W, AMITY_NOW_BAR_Y + AMITY_NOW_BAR_H);

    /* страница «Система»: тумблер автозагрузки */
    SetRect(&l->autostartBtn, 20, 288, 236, 308);
    /* страница «Система»: язык интерфейса и тема — под автозагрузкой,
       координаты совпадают с DrawSystemPage (colL=20, ширина 216) */
    SetRect(&l->langBtn, 20, 312, 236, 332);
    SetRect(&l->themeBtn, 20, 336, 236, 356);

    /* страница «Файлы»: карточка действий и кнопки */
    SetRect(&l->filesAccept,  196, 330, 316, 360);
    SetRect(&l->filesDecline, 324, 330, 444, 360);
    SetRect(&l->filesCancel,  232, 330, 408, 360);
    SetRect(&l->filesRetry,   196, 330, 316, 360);
    SetRect(&l->filesUpload,  232, 330, 408, 360);
    SetRect(&l->filesInstall, 196, 330, 316, 360);
    SetRect(&l->filesRollback, 16, 366, 156, 392);
    SetRect(&l->filesBack,    548, 366, 620, 392);

    /* вход в детальные страницы (хост v105): карточка погоды и карточка
       часов на главной, строки ленты на странице новостей */
    SetRect(&l->wxCard, 332, 92, 632, 200);
    SetRect(&l->clockCard, 8, 92, 328, 200);
    for (i = 0; i < 6; i++)
        SetRect(&l->newsRow[i], 16, 122 + i * 44, 624, 162 + i * 44);

    /* детальные страницы (хост v105): страница тела (8,92,624,328), кнопки
       внизу страницы как на «Файлах».  Редактор будильника: столбцы часов
       и минут вокруг крупного времени, тумблер и «Отмена»/«Сохранить». */
    SetRect(&l->wxDetailBack, 8 + 624 - 120, 92 + 328 - 36, 8 + 624 - 12, 92 + 328 - 8);
    SetRect(&l->newsReaderBack, 16, 384, 124, 412);
    SetRect(&l->newsReaderPrev, 8 + 624 - 136, 384, 8 + 624 - 80, 412);
    SetRect(&l->newsReaderNext, 8 + 624 - 72, 384, 8 + 624 - 16, 412);
    SetRect(&l->alarmEditHPlus,  128, 128, 184, 156);
    SetRect(&l->alarmEditHMinus, 128, 164, 184, 192);
    SetRect(&l->alarmEditMPlus,  456, 128, 512, 156);
    SetRect(&l->alarmEditMMinus, 456, 164, 512, 192);
    SetRect(&l->alarmEditToggle, 248, 196, 392, 226);
    SetRect(&l->alarmEditBack,   24, 384, 164, 412);
    SetRect(&l->alarmEditSave,  476, 384, 616, 412);
    (void)s;
}

static int InRect(const RECT *r, int x, int y)
{
    return x >= r->left && x < r->right && y >= r->top && y < r->bottom;
}

static void PageBody(AmityState *s)
{
    switch (s->page) {
    case AMITY_PAGE_CALENDAR:
        DrawCalendarPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_NEWS:
        DrawNewsPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_SYSTEM:
        DrawSystemPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_NOTES:
        DrawNotesPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_FILES:
        DrawFilesPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_WX_DETAIL:
        DrawWxPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_NEWS_READER:
        DrawNewsReaderPage(s, 8, 92, 624, 328);
        break;
    case AMITY_PAGE_ALARM_EDIT:
        DrawAlarmEditPage(s, 8, 92, 624, 328);
        break;
    default:
        DrawClockPanel(s, 8, 92, 320, 108);
        DrawWeatherPanel(s, 332, 92, 300, 108);
        DrawMacros(s, 8, 204, 624, 144);
        DrawNowPlaying(s, 8, 352, 624, 68);
        break;
    }
}

/* ---------- публичный интерфейс ---------- */
void amity_init(HDC refDc)
{
    BITMAPINFO bi;
    int i;
    fCur = 0;
    sUseBmpText = bmp_text_active();
    sLang = 0;                       /* по умолчанию русский */
    apply_theme(0);                  /* светлая палитра по умолчанию */

    /* 16-цветный вывод (VGA 640x480x4bpp и ниже): GDI схлопывает светлые
       градиенты часового арта в белый. Для часовых ассетов декодируем
       жёсткие цвета из 16-цветной палитры, чтобы цифры и панель читались. */
    sLowColor = (GetDeviceCaps(refDc, BITSPIXEL) * GetDeviceCaps(refDc, PLANES)) <= 4;

    for (i = 0; i < AMITY_PALETTE_COUNT; i++) {
        sPal[i].r = amity_palette[i][0];
        sPal[i].g = amity_palette[i][1];
        sPal[i].b = amity_palette[i][2];
        sPalDig[i] = sPal[i];
        sPalFace[i] = sPal[i];
    }

    if (sLowColor) {
        /* dig_big / dig_sec: тёмно-синее тело, серая вторая грань, светлый
           обод, чёрный контур, белые блики — точные цвета 16-цветной VGA,
           GDI их не схлопывает. */
        sPalDig[10] = rgb(0, 0, 128);      /* основная грань — тёмно-синий */
        sPalDig[9]  = rgb(128, 128, 128);  /* вторая грань — серый */
        sPalDig[19] = rgb(192, 192, 192);  /* обод — светло-серый */
        sPalDig[2]  = rgb(0, 0, 0);        /* контур — чёрный */
        sPalDig[20] = rgb(0, 0, 0);        /* контур — чёрный */
        sPalDig[11] = rgb(0, 0, 128);      /* тёмный оттенок — тёмно-синий */
        sPalDig[6]  = rgb(255, 255, 255);  /* блик — белый */
        /* лицевая панель часов: фон светло-серый, яркие орбиты/звёзды — белый */
        sPalFace[7]  = rgb(192, 192, 192);
        sPalFace[8]  = rgb(192, 192, 192);
        sPalFace[13] = rgb(192, 192, 192);
        sPalFace[19] = rgb(192, 192, 192);
        sPalFace[6]  = rgb(255, 255, 255);
    }

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sW;
    bi.bmiHeader.biHeight = -sH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    sBmp = CreateDIBSection(refDc, &bi, DIB_RGB_COLORS, (void **)&sBits, NULL, 0);
    sDc = CreateCompatibleDC(refDc);
    sOldBmp = SelectObject(sDc, sBmp);
    SetBkMode(sDc, TRANSPARENT);

    fSmall = CreateFontA(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, RUSSIAN_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                         DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    fBold = CreateFontA(-11, 0, 0, 0, FW_BOLD, 0, 0, 0, RUSSIAN_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    fHead = CreateFontA(-13, 0, 0, 0, FW_BOLD, 0, 0, 0, RUSSIAN_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    fBig = CreateFontA(-20, 0, 0, 0, FW_BOLD, 0, 0, 0, RUSSIAN_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                       DEFAULT_PITCH | FF_SWISS, "Arial");
    fTitle = CreateFontA(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, RUSSIAN_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                         DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    fTiny = CreateFontA(-9, 0, 0, 0, FW_NORMAL, 0, 0, 0, RUSSIAN_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    fLogo = CreateFontA(-30, 0, 0, 0, FW_BOLD, 0, 0, 0, RUSSIAN_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, "Arial");
    fLogoSub = CreateFontA(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, RUSSIAN_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");

    for (i = 0; i < (int)(sizeof(amity_images) / sizeof(amity_images[0])); i++) {
        int n = amity_images[i].w * amity_images[i].h;
        sImg[i] = (unsigned int *)malloc(n * sizeof(unsigned int));
        if (sImg[i]) RleDecode(amity_images[i].rle, amity_images[i].len, sImg[i], n,
                               PaletteFor(i));
    }
    SetF(fSmall);
}

void amity_shutdown(void)
{
    int i;
    if (sDc) {
        SelectObject(sDc, sOldBmp);
        DeleteDC(sDc);
        sDc = 0;
    }
    if (sBmp) {
        DeleteObject(sBmp);
        sBmp = 0;
    }
    if (fSmall) DeleteObject(fSmall);
    if (fBold) DeleteObject(fBold);
    if (fHead) DeleteObject(fHead);
    if (fBig) DeleteObject(fBig);
    if (fTitle) DeleteObject(fTitle);
    if (fTiny) DeleteObject(fTiny);
    if (fLogo) DeleteObject(fLogo);
    if (fLogoSub) DeleteObject(fLogoSub);
    for (i = 0; i < (int)(sizeof(sImg) / sizeof(sImg[0])); i++) {
        if (sImg[i]) { free(sImg[i]); sImg[i] = 0; }
    }
}

void amity_render(HDC targetDc, AmityState *s)
{
    if (!sDc || !sBits) return;
    /* Язык и тема кадра берутся из состояния страницы (main.cpp кладёт их из
       amity.ini, переключатели на «Системе» меняют сразу и сохраняют). */
    sLang = (s && s->lang) ? 1 : 0;
    apply_theme(s && s->theme);
    /* Кадр рисуется поверх предыдущего в том же буфере, а между панелями
       остаются щели в несколько пикселей. Без полной очистки оттуда
       проступают обрезки прошлой страницы. */
    Fill(0, 0, sW, sH, C_FACE);
    DrawBanner(s);
    PageBody(s);
    DrawNav(s, 424);
    DrawStatus(s);
    if (s->alarmRinging) DrawAlarmOverlay(s);
    BitBlt(targetDc, 0, 0, sW, sH, sDc, 0, 0, SRCCOPY);
}

int amity_hit_test(AmityState *s, int x, int y)
{
    AmityLayout l;
    int i;
    Layout(s, &l);
    if (s->alarmRinging) {
        if (InRect(&l.alarmStop, x, y)) return AMITY_ACT_ALARM_STOP;
        if (InRect(&l.alarmSnooze, x, y)) return AMITY_ACT_ALARM_SNOOZE;
        return AMITY_ACT_NONE;
    }
    /* кнопки на баннере доступны с любой страницы */
    if (InRect(&l.notesBtn, x, y)) return AMITY_ACT_NOTES;
    if (InRect(&l.filesBtn, x, y)) return AMITY_ACT_FILES;
    for (i = 0; i < 4; i++) {
        if (InRect(&l.nav[i], x, y)) return AMITY_ACT_NAV_FIRST + i;
    }
    if (s->page == AMITY_PAGE_HOME) {
        /* детальные страницы (хост v105): карточка погоды открывает прогноз
           только при DETAILS|1 (старый хост её не знает).  Карточка часов —
           редактор будильника — доступна всегда: правка живёт локально
           (escrow), а ALARM_SET уходит хосту при DETAILS|1 или после
           переподключения. */
        if (s->detailsOn && InRect(&l.wxCard, x, y)) return AMITY_ACT_WX_DETAIL;
        if (InRect(&l.clockCard, x, y)) return AMITY_ACT_ALARM_EDIT;
        for (i = 0; i < 6 && i < s->macroCount; i++) {
            if (InRect(&l.macroBtn[i], x, y)) return AMITY_ACT_MACRO_FIRST + i;
        }
        /* плеер: кнопки только при валидном треке, полоса — при перемотке */
        if (s->trackValid) {
            if (InRect(&l.nowPrev, x, y)) return AMITY_ACT_NOW_PREV;
            if (InRect(&l.nowToggle, x, y)) return AMITY_ACT_NOW_TOGGLE;
            if (InRect(&l.nowNext, x, y)) return AMITY_ACT_NOW_NEXT;
        }
        if (s->trackValid && s->trackSeekable) {
            if (InRect(&l.nowSeek, x, y)) return AMITY_ACT_NOW_SEEK;
        }
    }
    if (s->page == AMITY_PAGE_CALENDAR) {
        if (InRect(&l.calPrev, x, y)) return AMITY_ACT_CAL_PREV;
        if (InRect(&l.calNext, x, y)) return AMITY_ACT_CAL_NEXT;
        if (EventsMode(s)) {
            if (InRect(&l.calEvPrev, x, y)) return AMITY_ACT_CAL_EV_PREV;
            if (InRect(&l.calEvNext, x, y)) return AMITY_ACT_CAL_EV_NEXT;
        }
        for (i = 0; i < 42; i++) {
            if (InRect(&l.calDay[i], x, y)) return AMITY_ACT_CAL_DAY_FIRST + i;
        }
    }
    if (s->page == AMITY_PAGE_NEWS) {
        /* строки ленты открывают чтение новости (хост v105): только при
           DETAILS|1, когда NEWS_REF дал id строки */
        if (s->detailsOn) {
            for (i = 0; i < 6 && i < s->newsCount; i++) {
                if (s->newsId[i][0] && InRect(&l.newsRow[i], x, y))
                    return AMITY_ACT_NEWS_OPEN_FIRST + i;
            }
        }
    }
    if (s->page == AMITY_PAGE_SYSTEM) {
        if (InRect(&l.ping, x, y)) return AMITY_ACT_PING;
        if (InRect(&l.autostartBtn, x, y)) return AMITY_ACT_AUTOSTART;
        if (InRect(&l.langBtn, x, y)) return AMITY_ACT_LANG_TOGGLE;
        if (InRect(&l.themeBtn, x, y)) return AMITY_ACT_THEME_TOGGLE;
    }
    if (s->page == AMITY_PAGE_NOTES) {
        if (InRect(&l.notesCanvas, x, y)) return AMITY_ACT_NOTE_CANVAS;
        if (InRect(&l.notesClear, x, y)) return AMITY_ACT_NOTE_CLEAR;
        if (InRect(&l.notesSend, x, y)) return AMITY_ACT_NOTE_SEND;
        if (InRect(&l.notesBack, x, y)) return AMITY_ACT_NOTE_BACK;
    }
    if (s->page == AMITY_PAGE_WX_DETAIL) {
        if (InRect(&l.wxDetailBack, x, y)) return AMITY_ACT_WX_DETAIL_BACK;
    }
    if (s->page == AMITY_PAGE_NEWS_READER) {
        if (InRect(&l.newsReaderBack, x, y)) return AMITY_ACT_NEWS_READER_BACK;
        if (s->newsReaderPages > 0) {
            if (s->newsReaderPage > 1 && InRect(&l.newsReaderPrev, x, y))
                return AMITY_ACT_NEWS_READER_PREV;
            if (s->newsReaderPage < s->newsReaderPages && InRect(&l.newsReaderNext, x, y))
                return AMITY_ACT_NEWS_READER_NEXT;
        }
    }
    if (s->page == AMITY_PAGE_ALARM_EDIT) {
        if (InRect(&l.alarmEditBack, x, y)) return AMITY_ACT_ALARM_EDIT_BACK;
        if (InRect(&l.alarmEditSave, x, y)) return AMITY_ACT_ALARM_EDIT_SAVE;
        if (InRect(&l.alarmEditHPlus, x, y)) return AMITY_ACT_ALARM_EDIT_HPLUS;
        if (InRect(&l.alarmEditHMinus, x, y)) return AMITY_ACT_ALARM_EDIT_HMINUS;
        if (InRect(&l.alarmEditMPlus, x, y)) return AMITY_ACT_ALARM_EDIT_MPLUS;
        if (InRect(&l.alarmEditMMinus, x, y)) return AMITY_ACT_ALARM_EDIT_MMINUS;
        if (InRect(&l.alarmEditToggle, x, y)) return AMITY_ACT_ALARM_EDIT_TOGGLE;
    }
    if (s->page == AMITY_PAGE_FILES) {
        if (s->updRollback && InRect(&l.filesRollback, x, y))
            return AMITY_ACT_FILES_ROLLBACK;
        if (InRect(&l.filesBack, x, y)) return AMITY_ACT_FILES_BACK;
        if (s->ftBusy) {
            if (InRect(&l.filesCancel, x, y)) return AMITY_ACT_FILES_CANCEL;
        } else if (s->putPending) {
            if (InRect(&l.filesCancel, x, y)) return AMITY_ACT_FILES_CANCEL;
        } else if (s->putDone) {
            if (InRect(&l.filesUpload, x, y)) return AMITY_ACT_FILES_UPLOAD;
        } else if (s->ftState == AMITY_FT_UI_ERROR) {
            if ((s->offerToken[0] || s->putPath[0]) &&
                InRect(&l.filesRetry, x, y)) return AMITY_ACT_FILES_RETRY;
            if (s->offerToken[0]) {
                if (InRect(&l.filesDecline, x, y)) return AMITY_ACT_FILES_DECLINE;
            } else if (InRect(&l.filesCancel, x, y)) return AMITY_ACT_FILES_CANCEL;
        } else if (s->offerToken[0]) {
            if (InRect(&l.filesAccept, x, y)) return AMITY_ACT_FILES_ACCEPT;
            if (InRect(&l.filesDecline, x, y)) return AMITY_ACT_FILES_DECLINE;
        } else if (s->ftState == AMITY_FT_UI_ERROR) {
            if ((s->offerToken[0] || s->putPath[0]) &&
                InRect(&l.filesRetry, x, y)) return AMITY_ACT_FILES_RETRY;
            if (s->offerToken[0]) {
                if (InRect(&l.filesDecline, x, y)) return AMITY_ACT_FILES_DECLINE;
            } else if (InRect(&l.filesCancel, x, y)) return AMITY_ACT_FILES_CANCEL;
        } else if (s->ftState == AMITY_FT_UI_DONE) {
            if (s->offerKind == AMITY_OFFER_KIND_UPDATE && s->updReady &&
                !(s->putToken[0] && !s->putDone)) {
                if (InRect(&l.filesInstall, x, y)) return AMITY_ACT_FILES_INSTALL;
                /* «Отправить файл» в этом виде нарисована правее «Установить» */
                if (InRect(&l.filesUpload, x, y) || InRect(&l.filesDecline, x, y))
                    return AMITY_ACT_FILES_UPLOAD;
            } else if (InRect(&l.filesUpload, x, y)) {
                return AMITY_ACT_FILES_UPLOAD;
            }
        } else if (s->filesOn) {
            if (InRect(&l.filesUpload, x, y)) return AMITY_ACT_FILES_UPLOAD;
        }
    }
    return AMITY_ACT_NONE;
}

/* ---------- инкрементальная дорисовка штриха заметок ---------- */

/* Чернила из notes_bits() пишутся в буфер кадра только в прямоугольнике
   холста (x0,y0)-(x1,y1), затем этот прямоугольник копируется в targetDc.
   Координаты — холста (0..AMITY_NOTE_W-1), как у notes_line.  Полный кадр не
   перерисовывается: так штрих на 486 не жрёт время и не роняет промежуточные
   WM_MOUSEMOVE.  Полный WM_PAINT всё равно восстанавливает кадр из тех же
   битов, так что картинки не расходятся. */
void amity_note_ink(HDC targetDc, AmityState *s, int x0, int y0, int x1, int y1)
{
    const unsigned char *bits = notes_bits();
    int lx, ty, rx, by, px, py;
    (void)s;

    if (!sDc || !sBits) return;
    lx = x0 < x1 ? x0 : x1;
    rx = x0 > x1 ? x0 : x1;
    ty = y0 < y1 ? y0 : y1;
    by = y0 > y1 ? y0 : y1;
    if (lx < 0) lx = 0;
    if (ty < 0) ty = 0;
    if (rx >= AMITY_NOTE_W) rx = AMITY_NOTE_W - 1;
    if (by >= AMITY_NOTE_H) by = AMITY_NOTE_H - 1;
    if (rx < lx || by < ty) return;

    for (py = ty; py <= by; py++) {
        const unsigned char *brow = bits + py * (AMITY_NOTE_W / 8);
        unsigned int *row = sBits + (AMITY_NOTE_Y + py) * sW + AMITY_NOTE_X;
        for (px = lx; px <= rx; px++) {
            if (brow[px >> 3] & (0x80 >> (px & 7)))
                row[px] = Pix(C_NOTE_INK);
        }
    }

    /* повреждённый прямоугольник на экране: тот же холст, сдвинутый на
       AMITY_NOTE_X/Y.  BitBlt малого rect вместо полного кадра. */
    {
        int sx = AMITY_NOTE_X + lx;
        int sy = AMITY_NOTE_Y + ty;
        int sw = rx - lx + 1;
        int sh = by - ty + 1;
        BitBlt(targetDc, sx, sy, sw, sh, sDc, sx, sy, SRCCOPY);
    }
}
