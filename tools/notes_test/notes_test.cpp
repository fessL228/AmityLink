/* Оффлайн-тест рисования холста заметок (notes.cpp).

   Проверяет Брезенхема notes_line на всех характерных случаях: горизонталь
   (ломалась старая симметричная версия — рисовалась одна точка), вертикаль,
   обе диагонали, пологий наклон, обрезку по краям холста (штрих входит
   снаружи и выходит за холст), стирание тем же путём.  notes.cpp включается
   целиком; store-зависимости (store_notes_load/save) заменяются стабами —
   файлы тест не трогает.

   Сборка: tools/notes_test/build.bat (Windows x86, MSVC 14.44).
*/

#define static            /* сделать внутренности notes.cpp видимыми тесту */
#include <windows.h>
#include <string.h>
#include <stdio.h>

/* Стаб вместо store.cpp: notes_load/notes_save тест не зовёт. */
int store_notes_load(unsigned char *bits, int bytes)
{
    (void)bits;
    (void)bytes;
    return 0;
}

void store_notes_save(const unsigned char *bits, int bytes)
{
    (void)bits;
    (void)bytes;
}

#include "notes.cpp"
#undef static

static int gChecks;
static int gFail;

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

static int pixel_get(int x, int y)
{
    int idx, mask;
    if (x < 0 || x >= AMITY_NOTE_W || y < 0 || y >= AMITY_NOTE_H) return 0;
    idx = y * (AMITY_NOTE_W / 8) + (x >> 3);
    mask = 0x80 >> (x & 7);
    return (sBits[idx] & mask) ? 1 : 0;
}

static int count_set(void)
{
    int n = 0, i;
    for (i = 0; i < AMITY_NOTE_BYTES; i++) {
        unsigned char b = sBits[i];
        while (b) { n += b & 1; b >>= 1; }
    }
    return n;
}

/* ---------- горизонталь и вертикаль ---------- */

static void test_axes(void)
{
    int x;

    notes_clear();
    notes_line(10, 100, 40, 100, 1);            /* вперёд */
    eq_int(count_set(), 31, "horizontal count");
    for (x = 10; x <= 40; x++) ok(pixel_get(x, 100), "horizontal painted");
    ok(!pixel_get(9, 100), "horizontal left outside");
    ok(!pixel_get(41, 100), "horizontal right outside");

    notes_clear();
    notes_line(40, 100, 10, 100, 1);            /* назад — тот же набор */
    eq_int(count_set(), 31, "horizontal reverse count");
    for (x = 10; x <= 40; x++) ok(pixel_get(x, 100), "horizontal reverse painted");
    ok(!pixel_get(42, 100), "horizontal reverse outside");

    notes_clear();
    notes_line(50, 10, 50, 50, 1);              /* вертикаль вниз */
    eq_int(count_set(), 41, "vertical count");
    ok(pixel_get(50, 10) && pixel_get(50, 30) && pixel_get(50, 50),
       "vertical painted");
    ok(!pixel_get(50, 9) && !pixel_get(50, 51), "vertical outside");

    notes_clear();
    notes_line(50, 50, 50, 10, 1);              /* вертикаль вверх */
    eq_int(count_set(), 41, "vertical up count");
    ok(pixel_get(50, 10) && pixel_get(50, 50), "vertical up painted");
}

/* ---------- диагонали и пологий наклон ---------- */

static void test_diagonals(void)
{
    int i;

    notes_clear();
    notes_line(0, 0, 30, 30, 1);                /* ↘ */
    eq_int(count_set(), 31, "diag down-right count");
    for (i = 0; i <= 30; i++) ok(pixel_get(i, i), "diag down-right path");

    notes_clear();
    notes_line(0, 30, 30, 0, 1);                /* ↗ */
    eq_int(count_set(), 31, "diag up-right count");
    for (i = 0; i <= 30; i++) ok(pixel_get(i, 30 - i), "diag up-right path");

    /* пологий наклон 10:3: 11 точек, x растёт на 1, y не убывает, концы точны */
    {
        int i, y, prevY = -1, n = 0;
        notes_clear();
        notes_line(0, 0, 10, 3, 1);
        eq_int(count_set(), 11, "slope count");
        for (i = 0; i <= 10; i++) {
            int found = 0;
            for (y = 0; y < 4; y++) {
                if (pixel_get(i, y)) {
                    found = 1;
                    ok(y >= prevY, "slope y monotonic");
                    prevY = y;
                }
            }
            ok(found, "slope one pixel per x");
            n += found ? 1 : 0;
        }
        eq_int(n, 11, "slope x span full");
        ok(pixel_get(0, 0) && pixel_get(10, 3), "slope endpoints exact");
    }
}

/* ---------- обрезка по краям холста ---------- */

static void test_clipping(void)
{
    int x;

    /* штрих входит снаружи слева: рисуются только пиксели внутри холста */
    notes_clear();
    notes_line(-10, 50, 15, 50, 1);
    eq_int(count_set(), 16, "clip left count");
    for (x = 0; x <= 15; x++) ok(pixel_get(x, 50), "clip left painted");
    ok(!pixel_get(16, 50) && !pixel_get(17, 50), "clip left stops at 15");

    /* штрих выходит за правый край */
    notes_clear();
    notes_line(310, 10, 330, 10, 1);
    eq_int(count_set(), 10, "clip right count");
    for (x = 310; x < 320; x++) ok(pixel_get(x, 10), "clip right painted");
    ok(!pixel_get(319 + 1, 10), "clip right no overflow");

    /* целиком за пределами: холст пуст */
    notes_clear();
    notes_line(400, 5, 420, 25, 1);
    eq_int(count_set(), 0, "clip offscreen empty");
    notes_line(-30, -20, -10, -5, 1);
    eq_int(count_set(), 0, "clip offscreen empty 2");

    /* стирание тем же путём */
    notes_clear();
    notes_line(10, 10, 20, 10, 1);
    eq_int(count_set(), 11, "erase draw count");
    notes_line(10, 10, 20, 10, 0);
    eq_int(count_set(), 0, "erase clears");

    /* точка */
    notes_clear();
    notes_line(7, 7, 7, 7, 1);
    eq_int(count_set(), 1, "dot paints one pixel");
    ok(pixel_get(7, 7), "dot pixel");
}

/* ---------- main ---------- */

int main(void)
{
    printf("AmityLink notes test: canvas %dx%d\n", AMITY_NOTE_W, AMITY_NOTE_H);

    test_axes();
    test_diagonals();
    test_clipping();

    printf("notes_test: %d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
