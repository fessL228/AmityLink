/* Проверка программного растрового текста без изображений.

   Сверяет bmp_text_render/bmp_text_width из tablet/src/bmp_text.cpp с
   эталонными глифами tools/bmpfont/build/reference.h, которые генерует тот
   же парсер BDF, что и tablet/src/bitmap_font.h.  Каждый байт CP1251
   рисуется в буфер пикселей и сравнивается попиксельно с эталоном: битовый
   порядок, смещения bbox, базовая линия, advance и обрезка по краям буфера.

   Дополнительно печатает готовые строки в ASCII-art, чтобы читаемость
   кириллицы можно было проверить глазами в тексте.

   Сборка и запуск (x86, любой свежий MSVC):
     cl /nologo /W3 /O2 test_bmp_text.cpp ..\..\tablet\src\bmp_text.cpp /link
     test_bmp_text.exe
*/

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "bmp_text.h"
#include "reference.h"

#define BW 64
#define BH 64

static unsigned int gBuf[BW * BH];
static int gChecks, gFailed;

static void fail(const char *what, int b, int r, int c)
{
    printf("FAIL %s byte=0x%02X row=%d col=%d\n", what, b, r, c);
    gFailed++;
}

static void check_ok(const char *what)
{
    gChecks++;
}

/* Рисует один глиф байта b в буфер и сверяет с ref_glyphs[b]. */
static void check_glyph(int b)
{
    const RefGlyph *ref = &ref_glyphs[b];
    char s[2];
    int r, c, count = 0, refCount = 0, bad = 0;
    const int X0 = 8, Y0 = 8;

    s[0] = (char)b;
    s[1] = 0;
    memset(gBuf, 0, sizeof(gBuf));
    bmp_text_render(gBuf, BW, BH, X0, Y0, s, 1u);

    for (r = 0; r < ref->h; r++) {
        unsigned char row = ref->rows[r];
        for (c = 0; c < ref->w; c++) {
            if (row & (0x80u >> c)) refCount++;
        }
    }
    for (r = 0; r < ref->h; r++) {
        int py = (Y0 + REF_FONT_ASCENT) - (ref->yoff + ref->h - 1) + r;
        unsigned char row = ref->rows[r];
        for (c = 0; c < ref->w; c++) {
            int px = X0 + ref->xoff + c;
            unsigned int got = (py >= 0 && py < BH && px >= 0 && px < BW)
                               ? gBuf[py * BW + px] : 0u;
            int want = (row & (0x80u >> c)) ? 1 : 0;
            if (got != (unsigned int)want) {
                fail("glyph pixel", b, r, c);
                bad++;
            }
            if (want) count++;
        }
    }
    /* больше ничего рисоваться не должно: в буфере ровно столько пикселей,
       сколько единиц в эталонном глифе */
    {
        int total = 0;
        for (r = 0; r < BH; r++)
            for (c = 0; c < BW; c++)
                if (gBuf[r * BW + c]) total++;
        if (total != refCount) {
            printf("FAIL glyph 0x%02X extra pixels: drawn %d ref %d\n",
                   b, total, refCount);
            gFailed++;
        }
    }
    if (!bad) check_ok("glyph");
}

/* Обрезка: левый и правый края буфера не должны ломать рисование и не
   должны писать за пределы.  Буфер заполнен сентинелом; после отрисовки
   каждый пиксель обязан быть либо сентинелом, либо ожидаемым пикселем. */
static void check_clip(int b, int x)
{
    const RefGlyph *ref = &ref_glyphs[b];
    char s[2];
    int r, c, bad = 0;
    int gx = x + ref->xoff;                       /* абсолютный верхний левый угол глифа */
    int gy = (4 + REF_FONT_ASCENT) - (ref->yoff + ref->h - 1);

    s[0] = (char)b;
    s[1] = 0;
    for (r = 0; r < BH * BW; r++) gBuf[r] = 0xDEADBEEFu;
    bmp_text_render(gBuf, BW, BH, x, 4, s, 0x01020304u);

    for (r = 0; r < BH; r++) {
        int rr = r - gy;                  /* строка глифа или вне глифа */
        for (c = 0; c < BW; c++) {
            int cc = c - gx;              /* колонка глифа или вне глифа */
            unsigned int val = gBuf[r * BW + c];
            int want = (rr >= 0 && rr < ref->h && cc >= 0 && cc < ref->w &&
                        (ref->rows[rr] & (0x80u >> cc))) ? 1 : 0;
            if (val != 0xDEADBEEFu && val != 0x01020304u) {
                fail("clip sentinel", b, r, c);
                bad++;
            } else if (val == 0x01020304u && !want) {
                fail("clip extra", b, r, c);
                bad++;
            } else if (val == 0xDEADBEEFu && want) {
                fail("clip missing", b, r, c);
                bad++;
            }
        }
    }
    if (!bad) check_ok("clip");
}

static void check_width(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    int ref = 0, got;
    while (*p) {
        ref += ref_glyphs[*p].adv;
        p++;
    }
    got = bmp_text_width(s);
    if (got != ref) {
        printf("FAIL width \"%s\": got %d ref %d\n", s, got, ref);
        gFailed++;
    } else {
        check_ok("width");
    }
}

/* Печатает строку, нарисованную растровым путём, как ASCII-art. */
static void art(const char *label, const char *s)
{
    int r, c;
    printf("== %s ==\n", label);
    memset(gBuf, 0, sizeof(gBuf));
    bmp_text_render(gBuf, BW, BH, 0, 0, s, 1u);
    for (r = 0; r < BH; r++) {
        char line[BW + 1];
        int any = 0;
        for (c = 0; c < BW; c++) {
            line[c] = gBuf[r * BW + c] ? '#' : '.';
            if (gBuf[r * BW + c]) any = 1;
        }
        line[BW] = 0;
        if (any) printf("  %s\n", line);
    }
}

int main(void)
{
    char s2[2];
    int b;

    /* детектор: на NT-семействе без принуждения растровый путь выключен.
       getenv() читает кэш CRT, поэтому переменную ставим через _putenv, а не
       SetEnvironmentVariableA. */
    _putenv("AMITY_FORCE_BMP_TEXT=");
    if (bmp_text_active()) {
        printf("FAIL bmp_text_active default (expected 0 on NT)\n");
        gFailed++;
    } else {
        check_ok("active default");
    }
    _putenv("AMITY_FORCE_BMP_TEXT=1");
    if (!bmp_text_active()) { printf("FAIL bmp_text_active force=1\n"); gFailed++; }
    else check_ok("active force=1");
    _putenv("AMITY_FORCE_BMP_TEXT=0");
    if (bmp_text_active()) { printf("FAIL bmp_text_active force=0\n"); gFailed++; }
    else check_ok("active force=0");
    _putenv("AMITY_FORCE_BMP_TEXT=");

    for (b = 0x00; b < 0x100; b++) {
        check_glyph(b);
        check_clip(b, -5);
        check_clip(b, BW - 3);
        check_clip(b, BW + 7);
    }

    check_width("GLavnaya");
    check_width("\xC3\xEB\xE0\xE2\xED\xE0\xFF");            /* Главная */
    check_width("\xC1\xF3\xE4\xE8\xEB\xFC\xED\xE8\xEA");    /* Будильник */
    check_width("\xCF\xEE\xE4\xEA\xEB\xFE\xF7\xE5\xED\xEE");/* Подключено */

    /* много глифов подряд: суммарный advance и сумма пикселей */
    {
        const char *s = "\xC1\xE0\xE1\xF3\xF8\xEA\xE0";     /* Бабушка */
        int refCount = 0, total = 0;
        const unsigned char *p = (const unsigned char *)s;
        while (*p) {
            const RefGlyph *ref = &ref_glyphs[*p];
            int r, c;
            for (r = 0; r < ref->h; r++)
                for (c = 0; c < ref->w; c++)
                    if (ref->rows[r] & (0x80u >> c)) refCount++;
            p++;
        }
        memset(gBuf, 0, sizeof(gBuf));
        bmp_text_render(gBuf, BW, BH, 1, 1, s, 1u);
        for (b = 0; b < BH * BW; b++) if (gBuf[b]) total++;
        if (total != refCount) {
            printf("FAIL multi-glyph pixel sum: drawn %d ref %d\n", total, refCount);
            gFailed++;
        } else {
            check_ok("multi-glyph sum");
        }
    }

    art("Главная", "\xC3\xEB\xE0\xE2\xED\xE0\xFF");
    art("Будильник", "\xC1\xF3\xE4\xE8\xEB\xFC\xED\xE8\xEA");
    art("Подключено", "\xCF\xEE\xE4\xEA\xEB\xFE\xF7\xE5\xED\xEE");
    art("Дата · 13 ноября", "\xC4\xE0\xF2\xE0 \xB7 13 \xED\xEE\xFF\xE1\xF0\xFF");

    (void)s2;
    printf("bitmap text: %d checks, %d failed\n", gChecks, gFailed);
    return gFailed ? 1 : 0;
}
