/* Заметки планшета: холст 320x200, 1 бит на пиксель.  См. notes.h. */

#include <windows.h>
#include <string.h>
#include "notes.h"
#include "store.h"

static unsigned char sBits[AMITY_NOTE_BYTES];
static unsigned char sSnap[AMITY_NOTE_BYTES];

const unsigned char *notes_bits(void)
{
    return sBits;
}

void notes_clear(void)
{
    memset(sBits, 0, sizeof sBits);
}

void notes_set_pixel(int x, int y, int ink)
{
    int idx, mask;
    if (x < 0 || x >= AMITY_NOTE_W || y < 0 || y >= AMITY_NOTE_H) return;
    idx = y * (AMITY_NOTE_W / 8) + (x >> 3);
    mask = 0x80 >> (x & 7);                    /* старший бит — левый пиксель */
    if (ink) sBits[idx] |= (unsigned char)mask;
    else     sBits[idx] &= (unsigned char)~mask;
}

/* Брезенхем по доминирующей оси с обрезкой по границам холста: точки вне
   холста не пишем, но шагаем по полной прямой, чтобы штрих к краю не
   обрывался раньше.  Симметричная версия с err = step/2 и двумя ветками
   e2 >= dx / e2 <= dy ломалась на горизонтали (dx=10, dy=0: не срабатывала
   ни одна ветка, рисовалась одна точка) и на пологих наклонах. */
void notes_path(int x0, int y0, int x1, int y1, notes_path_cb fn, void *ctx)
{
    int dx, dy, step, sx, sy, err, i;

    dx = x1 - x0;
    dy = y1 - y0;
    if (dx < 0) { dx = -dx; sx = -1; } else sx = 1;
    if (dy < 0) { dy = -dy; sy = -1; } else sy = 1;
    step = (dx > dy) ? dx : dy;
    /* Доминирующая ось шагает всегда, вторая — по накопленной ошибке.
       err = step/2 смещает на полшага, чтобы линия была симметричной. */
    err = step / 2;
    for (i = 0; i <= step; i++) {
        if (x0 >= 0 && x0 < AMITY_NOTE_W && y0 >= 0 && y0 < AMITY_NOTE_H)
            fn(x0, y0, ctx);
        if (i == step) break;
        if (dx > dy) {
            err += dy;                      /* доминирует X */
            if (err >= step) { err -= step; y0 += sy; }
            x0 += sx;
        } else {
            err += dx;                      /* доминирует Y или диагональ */
            if (err >= step) { err -= step; x0 += sx; }
            y0 += sy;
        }
    }
}

typedef struct { int ink; } LineCtx;

static void line_cb(int x, int y, void *ctx)
{
    notes_set_pixel(x, y, ((LineCtx *)ctx)->ink);
}

void notes_line(int x0, int y0, int x1, int y1, int ink)
{
    LineCtx c;
    c.ink = ink;
    notes_path(x0, y0, x1, y1, line_cb, &c);
}

int notes_load(void)
{
    return store_notes_load(sBits, (int)sizeof sBits);
}

void notes_save(void)
{
    store_notes_save(sBits, (int)sizeof sBits);
}

void notes_snapshot_copy(void)
{
    memcpy(sSnap, sBits, sizeof sBits);
}

const unsigned char *notes_snapshot_bits(void)
{
    return sSnap;
}
