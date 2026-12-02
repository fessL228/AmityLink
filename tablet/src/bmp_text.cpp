/* Программный растровый текст (западная Windows 95). См. bmp_text.h. */

#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define AMITY_BITMAP_FONT_IMPL
#include "bitmap_font.h"
#include "bmp_text.h"

int bmp_text_active(void)
{
    const char *force = getenv("AMITY_FORCE_BMP_TEXT");
    if (force) {
        if (force[0] == '1') return 1;
        if (force[0] == '0') return 0;
    }
    /* Западная Win9x: ACP не CP1251, а GDI всё равно переводит байты через
       ACP.  На NT-семействе (включая современные Windows) шрифтовой маппер
       справляется с RUSSIAN_CHARSET, там GDI оставляем. */
    if (GetACP() == 1251) return 0;
    return (GetVersion() & 0x80000000L) ? 1 : 0;
}

int bmp_text_width(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    int w = 0;
    while (*p) {
        w += bmp_glyphs[*p].adv;
        p++;
    }
    return w;
}

/* Плейсхолдер для отсутствующего глифа: рамка во всю ячейку.  В текущем
   наборе все байты CP1251 покрыты, ветка нужна только на случай сборки
   набора с дырами. */
static void Placeholder(unsigned int *bits, int sw, int sh,
                        int pen, int y, int adv)
{
    int r, c;
    int cell = BMP_FONT_ASCENT + BMP_FONT_DESCENT;
    if (adv <= 0) return;
    for (r = 0; r < cell; r++) {
        int py = y + r;
        if (py < 0 || py >= sh) continue;
        for (c = 0; c < adv; c++) {
            int px = pen + c;
            if (px < 0 || px >= sw) continue;
            if (r == 0 || r == cell - 1 || c == 0 || c == adv - 1)
                bits[py * sw + px] = 0xFFFFFFFFu;
        }
    }
}

void bmp_text_render(unsigned int *bits, int sw, int sh,
                     int x, int y, const char *s, unsigned int color)
{
    const unsigned char *p = (const unsigned char *)s;
    int pen = x;
    int base = y + BMP_FONT_ASCENT;

    while (*p) {
        const BmpGlyph *g = &bmp_glyphs[*p];

        if (g->bits == BMP_GLYPH_MISSING) {
            Placeholder(bits, sw, sh, pen, y, g->adv);
            pen += g->adv;
            p++;
            continue;
        }
        {
            int r, c;
            int gx = pen + g->xoff;
            /* Верх глифа: baseline минус (yoff + h - 1).  yoff считает от
               базовой линии вверх, отрицательный yoff — свисание вниз. */
            int gy = base - (g->yoff + g->h - 1);
            for (r = 0; r < g->h; r++) {
                unsigned char row = bmp_font_bits[g->bits + r];
                int py = gy + r;
                if (py < 0 || py >= sh) continue;
                for (c = 0; c < g->w; c++) {
                    int px = gx + c;
                    if (px < 0 || px >= sw) continue;
                    if (row & (0x80u >> c)) bits[py * sw + px] = color;
                }
            }
        }
        pen += g->adv;
        p++;
    }
}
