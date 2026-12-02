#ifndef AMITY_BMP_TEXT_H
#define AMITY_BMP_TEXT_H

/* Программный растровый текст для планшетного клиента AmityLink.

   Западная Windows 95 (ACP != 1251) рисует байты CP1251 через западную
   ANSI-кодовую страницу, и русские строки превращаются в «кракозябры»,
   несмотря на RUSSIAN_CHARSET в CreateFontA.  Когда bmp_text_active()
   возвращает ненулевое значение, render.cpp рисует строки с не-ASCII
   байтами этой функцией: встроенные глифы 6x10 из bitmap_font.h, честный
   пиксель-арт без сглаживания.  Чистый ASCII и все остальные платформы
   по-прежнему рисует GDI. */

/* Нужно ли вообще включать растровый текст (Win9x + ACP != 1251).
   Переменная окружения AMITY_FORCE_BMP_TEXT=1/0 принудительно включает или
   выключает путь и позволяет проверять его на современной Windows. */
int bmp_text_active(void);

/* Ширина строки в пикселях по advance-ширинам глифов. */
int bmp_text_width(const char *s);

/* Рисует строку в буфер 32-битных пикселей.  bits — начало строки пикселей,
   sw/sh — размеры буфера, x/y — верх левой ячейки текста, color — значение
   пикселя (уже в порядке 0x00BBGGRR, как в sBits).  Глифы обрезаются по
   границам буфера; вызовов за пределы буфера не бывает. */
void bmp_text_render(unsigned int *bits, int sw, int sh,
                     int x, int y, const char *s, unsigned int color);

#endif /* AMITY_BMP_TEXT_H */
