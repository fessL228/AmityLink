#ifndef AMITY_NOTES_H
#define AMITY_NOTES_H

/* Заметки планшета: холст 320x200, 1 бит на пиксель, старший бит первый,
   строка сверху вниз, 40 байт на строку.  Бит 1 — чернила.

   Модуль не знает ни сети, ни протокола: он только хранит биты и умеет
   рисовать.  Отправку ведёт main.cpp по снимку (notes_snapshot_*), чтобы
   «занятая» отправка не трогала холст, на котором пользователь продолжает
   рисовать. */

#define AMITY_NOTE_W 320
#define AMITY_NOTE_H 200
#define AMITY_NOTE_BYTES (AMITY_NOTE_W / 8 * AMITY_NOTE_H)   /* 8000 */

/* Положение холста на экране (совпадает с разметкой в render.cpp). */
#define AMITY_NOTE_X 24
#define AMITY_NOTE_Y 156

/* Пиксель чернил: 1 — нарисован, 0 — бумага. */
void notes_set_pixel(int x, int y, int ink);

/* Общий проход Брезенхема с обрезкой по холсту: вызывает fn(x, y, ctx) для
   каждой точки отрезка (точки вне холста не вызываются, но шаг по полной
   прямой идёт до края).  notes_line() рисует тем же проходом; по нему же
   main.cpp считает прямоугольник повреждения для инкрементальной отрисовки. */
typedef void (*notes_path_cb)(int x, int y, void *ctx);
void notes_path(int x0, int y0, int x1, int y1, notes_path_cb fn, void *ctx);

/* Линия Брезенхема: тот же проход, но чернила пишет в холст. */
void notes_line(int x0, int y0, int x1, int y1, int ink);

void notes_clear(void);

/* Доступ к битам холста (для отрисовки и отправки). */
const unsigned char *notes_bits(void);

/* Локальное сохранение: читает и пишет notes.dat рядом с EXE.
   Сохранение атомарное: сначала временный файл, затем переименование. */
int notes_load(void);      /* 1 — файл прочитан, 0 — холст пуст */
void notes_save(void);

/* Снимок холста для отправки: фиксирует биты в момент нажатия «Отправить».
   Последующие штрихи на живом холсте снимок не меняют. */
void notes_snapshot_copy(void);
const unsigned char *notes_snapshot_bits(void);

#endif
