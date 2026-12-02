# Растровый шрифт для программного текста (западная Windows 95)

Западная Windows 95 (кодовая страница не 1251) рисует байты CP1251 через
западную ANSI-страницу, поэтому русские надписи превращаются в «кракозябры»,
хотя `CreateFontA` просит `RUSSIAN_CHARSET`. Чтобы читать русский текст без
изменения настроек ОС, клиент планшета рисует строки с не-ASCII байтами
программно: `tablet/src/bmp_text.cpp` + сгенерированные глифы
`tablet/src/bitmap_font.h`. Чистый ASCII и все остальные платформы
по-прежнему рисует GDI (`render.cpp`).

## Шрифт и происхождение

Используется пиксельный шрифт **X11 misc-fixed 6x10 (ISO10646-1)** — честный
пиксель-арт, без сглаживания:

- файл: `src/6x10.bdf` (FONT `-Misc-Fixed-Medium-R-Normal--10-100-75-75-C-60-ISO10646-1`)
- источник: <https://github.com/ha1tch/bdf-fonts/blob/master/fonts/6x10.bdf> —
  поддерживаемый форк коллекции IT Studio Rech (<https://github.com/IT-Studio-Rech/bdf-fonts>)
- оригинал: семейство misc-fixed из X.Org X11 (public domain)
- закрепление: байты BDF хранятся в `src/`, SHA-256 вписан в заголовок
  `tablet/src/bitmap_font.h` (`sha256 290851ed…728366f7`)
- альтернатива: `src/5x8.bdf` (ascent 7 / descent 1) — `gen_bmp_font.py --font 5x8`

Запасной вариант «свои 5x7» не понадобился: скачивание BDF сработало.

## Генерация

```bat
python tools\bmpfont\gen_bmp_font.py            :: 6x10 (основной)
python tools\bmpfont\gen_bmp_font.py --font 5x8 :: запасной
```

Скрипт:

- парсит BDF (ENCODING, DWIDTH, BBX, BITMAP), сверяет CP1251-байты с
  Unicode-глифами по таблице CP1251→Unicode;
- пишет `tablet/src/bitmap_font.h` — таблица `BmpGlyph[256]` (advance, bbox,
  смещения, offset в пул байтов) + пул растровых строк; ASCII-only, C++98;
- пишет `tools/bmpfont/build/reference.h` — эталонные глифы для теста;
- печатает ASCII-art нескольких слов для проверки читаемости кириллицы.

## Как это работает в клиенте

`bmp_text_active()`: растровый путь включается, только если ОС — Win9x
(старший бит `GetVersion()`) **и** `GetACP() != 1251`. Переменная окружения
`AMITY_FORCE_BMP_TEXT=1/0` принудительно включает/выключает путь (для
проверки на современной Windows). В `render.cpp` строки, где есть байт
≥ 0x80, рисует `bmp_text_render()` прямо в 32-битный буфер кадра с обрезкой
по краям; ширина считается `bmp_text_width()`. Базовая линия — ascent
шрифта (8 px), свисающие элементы (й, ь, р, у, д, ц, щ) учтены через yoff.

## Тесты

```bat
tools\bmpfont\build_test.bat
```

Сверяет каждый глиф 0x00–0xFF попиксельно с эталоном `reference.h` в буфере
64×64, проверяет обрезку по левому/правому краю (в том числе полностью за
экраном — без записи за буфер), ширину строк и сумму пикселей многосимвольной
строки, детектор платформы, и печатает ASCII-art готовых строк. Ожидание:
`bitmap text: N checks, 0 failed`.

Сборки: `tablet\build_vc6.bat` (VC6 SP3), `tablet\build_check.bat`
(совместимость, MSVC x86), `tools\preview\build.bat` (просмотрщик; с
`AMITY_FORCE_BMP_TEXT=1` проверяется сам растровый путь на современной
Windows). Проверка на реальном планшете — за владельцем проекта.
