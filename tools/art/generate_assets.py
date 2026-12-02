#!/usr/bin/env python3
"""Генератор пиксель-арта AmityLink.

Рисует только целыми пикселями в ограниченной палитре (32 цвета), без
сглаживания и полупрозрачности. На выходе:
  references/generated/*.png       — для просмотра и сверки
  tablet/src/amity_assets.h        — RLE-данные для клиента Windows 95
"""
from pathlib import Path
from math import isqrt

ROOT = Path(__file__).resolve().parents[2]
OUT_PNG = ROOT / "references" / "generated"
OUT_HDR = ROOT / "tablet" / "src" / "amity_assets.h"

PALETTE = [
    (0, 0, 0),        # 0  чёрный
    (0, 0, 128),      # 1  тёмно-синий (заголовок окна)
    (0, 0, 64),       # 2  почти чёрный синий
    (64, 64, 64),     # 3  тёмно-серый
    (128, 128, 128),  # 4  серый
    (192, 192, 192),  # 5  серебро панели
    (255, 255, 255),  # 6  белый
    (223, 231, 255),  # 7  светлое небо
    (183, 200, 245),  # 8  небо средне
    (122, 149, 224),  # 9  небо тёмное
    (74, 100, 190),   # 10 синий дальний
    (42, 62, 140),    # 11 глубина
    (122, 90, 198),   # 12 фиолетовый акцент
    (170, 160, 235),  # 13 светлый акцент
    (255, 224, 64),   # 14 жёлтый
    (255, 160, 0),    # 15 оранжевый
    (0, 192, 0),      # 16 зелёный индикатор
    (224, 0, 0),      # 17 красный
    (96, 128, 216),   # 18 синяя кнопка
    (160, 176, 232),  # 19 синяя кнопка светлая
    (32, 48, 112),    # 20 тень синей кнопки
    (224, 224, 224),  # 21 светлый фон панели
    (255, 255, 192),  # 22 лёгкий жёлтый
    (0, 96, 0),       # 23 тёмно-зелёный
    (160, 96, 32),    # 24 коричневый
    (255, 200, 128),  # 25 телесный
    (0, 100, 168),    # 26 синий интерфейса
    (208, 216, 240),  # 27 голубоватый фон
    (16, 16, 16),     # 28 чёрный текст
    (240, 240, 240),  # 29 почти белый
    (112, 112, 112),  # 30 темнее серого
    (96, 96, 160),    # 31 синеватый полутон
]

T = -1  # прозрачный пиксель


class Canvas:
    def __init__(self, w, h, fill=0):
        self.w, self.h = w, h
        self.px = [fill] * (w * h)

    def set(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = c

    def get(self, x, y):
        if 0 <= x < self.w and 0 <= y < self.h:
            return self.px[y * self.w + x]
        return T

    def rect(self, x0, y0, w, h, c):
        for y in range(y0, y0 + h):
            for x in range(x0, x0 + w):
                self.set(x, y, c)

    def hline(self, x0, x1, y, c):
        for x in range(min(x0, x1), max(x0, x1) + 1):
            self.set(x, y, c)

    def vline(self, x, y0, y1, c):
        for y in range(min(y0, y1), max(y0, y1) + 1):
            self.set(x, y, c)

    def ellipse_fill(self, cx, cy, rx, ry, c):
        if rx <= 0 or ry <= 0:
            if ry == 0:
                self.hline(cx - rx, cx + rx, cy, c)
            return
        for y in range(cy - ry, cy + ry + 1):
            t = (y - cy) / ry
            v = 1.0 - t * t
            if v < 0:
                continue
            dx = int((v ** 0.5) * rx)
            self.hline(cx - dx, cx + dx, y, c)


# --- шрифт для логотипа -----------------------------------------------------
FONT5 = {
    "A": [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "C": [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    "E": ["#####", "#....", "#....", "####.", "#....", "#....", "#####"],
    "I": ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"],
    "L": ["#....", "#....", "#....", "#....", "#....", "#....", "#####"],
    "M": ["#...#", "##.##", "#.#.#", "#...#", "#...#", "#...#", "#...#"],
    "N": ["#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"],
    "O": [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "R": ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"],
    "S": [".###.", "#...#", "#....", ".###.", "....#", "#...#", ".###."],
    "T": ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."],
    "U": ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "Y": ["#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."],
    "c": [".....", ".....", ".###.", "#....", "#....", "#....", ".###."],
    "e": [".....", ".....", ".###.", "#...#", "#####", "#....", ".###."],
    "i": ["..#..", ".....", ".##..", "..#..", "..#..", "..#..", ".###."],
    "l": ["##...", ".#...", ".#...", ".#...", ".#...", ".#...", ".###."],
    "n": [".....", ".....", "####.", "#...#", "#...#", "#...#", "#...#"],
    "o": [".....", ".....", ".###.", "#...#", "#...#", "#...#", ".###."],
    "r": [".....", ".....", "#.##.", "##...", "#....", "#....", "#...."],
    "t": ["..#..", "..#..", "#####", "..#..", "..#..", "..#..", "..##."],
    " ": [".....", ".....", ".....", ".....", ".....", ".....", "....."],
}


def text_mask(s, scale, slant=0):
    """Маска текста: True там, где пиксель закрашен."""
    glyphs = [FONT5[ch] for ch in s]
    w = len(glyphs) * 6 * scale
    h = 7 * scale
    mask = [[False] * w for _ in range(h)]
    for gi, g in enumerate(glyphs):
        ox = gi * 6 * scale
        for gy, row in enumerate(g):
            for gx, ch in enumerate(row):
                if ch != "#":
                    continue
                for sy in range(scale):
                    for sx in range(scale):
                        px = ox + gx * scale + sx
                        py = gy * scale + sy
                        px += (h - py) * slant // h
                        if 0 <= px < w:
                            mask[py][px] = True
    return mask


def draw_text(cv, x, y, s, scale, top, body, bottom, outline=None, slant=0):
    mask = text_mask(s, scale, slant)
    h = len(mask)
    w = len(mask[0]) if mask else 0
    if outline is not None:
        for yy in range(h):
            for xx in range(w):
                if not mask[yy][xx]:
                    continue
                for dy in (-1, 0, 1):
                    for dx in (-1, 0, 1):
                        cv.set(x + xx + dx, y + yy + dy, outline)
    for yy in range(h):
        t = yy / max(1, h - 1)
        col = top if t < 0.34 else (body if t < 0.72 else bottom)
        for xx in range(w):
            if mask[yy][xx]:
                cv.set(x + xx, y + yy, col)


# --- логотип ----------------------------------------------------------------
def make_logo():
    cv = Canvas(214, 54, T)
    # Тень на три пикселя вниз-вправо; тело плашки без обводки, иначе тонкие
    # штрихи 5x7 съедаются контуром и в буквах появляются полосы.
    draw_text(cv, 5, 4, "AMiTY", 4, 11, 11, 11, slant=1)
    draw_text(cv, 2, 1, "AMiTY", 4, 6, 6, 19, slant=1)
    draw_text(cv, 8, 36, "Control Center", 2, 11, 11, 11, slant=2)
    draw_text(cv, 5, 33, "Control Center", 2, 2, 2, 31, slant=2)
    return cv


# --- баннер -----------------------------------------------------------------
def make_banner():
    w, h = 640, 84
    cv = Canvas(w, h, 7)
    bands = [(0, 10, 10), (10, 18, 9), (18, 26, 8), (26, 40, 7), (40, 84, 27)]
    for y0, y1, col in bands:
        cv.rect(0, y0, w, y1 - y0, col)
    # диттеринг на границах полос — честные одиночные пиксели
    def dither(y, a, b, step=2):
        for x in range(0, w):
            if (x + y) % step == 0:
                cv.set(x, y, b)
            elif (x + y) % step == 1:
                cv.set(x, y, a)
    dither(9, 10, 9)
    dither(10, 9, 10)
    dither(17, 9, 8)
    dither(18, 8, 9)
    dither(25, 8, 7)
    dither(26, 7, 8)
    dither(39, 7, 27)
    dither(40, 27, 7)

    # облака
    def cloud(cx, cy, s):
        blobs = [(-11, 2, 9, 4), (-4, -3, 8, 6), (5, 0, 8, 5), (12, 3, 7, 3)]
        for ox, oy, rx, ry in blobs:
            cv.ellipse_fill(cx + ox * s // 2, cy + oy * s // 2, max(1, rx * s // 2), max(1, ry * s // 2), 6)
        for ox, oy, rx, ry in blobs:
            cv.ellipse_fill(cx + ox * s // 2, cy + oy * s // 2 + s, max(1, rx * s // 2), max(1, ry * s // 2 - s), 19)
        for ox, oy, rx, ry in blobs:
            cv.ellipse_fill(cx + ox * s // 2, cy + oy * s // 2 + 2 * s, max(1, rx * s // 2 - 1), 1, 18)

    cloud(128, 58, 3)
    cloud(300, 66, 2)
    cloud(64, 70, 2)

    # планета
    pcx, pcy, pr = 512, 48, 26
    for y in range(pcy - pr, pcy + pr + 1):
        t = (y - pcy) / pr
        v = 1.0 - t * t
        if v < 0:
            continue
        dx = int((v ** 0.5) * pr)
        for x in range(pcx - dx, pcx + dx + 1):
            u = (x - pcx) / max(1, dx)
            light = (1.0 - u) * 0.45 + (1.0 - t) * 0.35 + 0.3
            if light > 0.92:
                c = 6
            elif light > 0.78:
                c = 19
            elif light > 0.62:
                c = 18
            elif light > 0.44:
                c = 10
            else:
                c = 11
            cv.set(x, y, c)
    # меридианы и параллели
    for lon in range(-2, 3):
        for y in range(pcy - pr + 1, pcy + pr):
            t = (y - pcy) / pr
            v = 1.0 - t * t
            if v <= 0:
                continue
            dx = int((v ** 0.5) * pr)
            x = pcx + int(dx * lon / 3.2)
            base = cv.get(x, y)
            cv.set(x, y, {6: 19, 19: 18, 18: 10, 10: 11, 11: 2}.get(base, base))
    for lat in (-0.66, -0.33, 0.0, 0.33, 0.66):
        y = pcy + int(lat * pr)
        v = 1.0 - lat * lat
        dx = int((v ** 0.5) * pr)
        for x in range(pcx - dx, pcx + dx):
            base = cv.get(x, y)
            cv.set(x, y, {6: 19, 19: 18, 18: 10, 10: 11, 11: 2}.get(base, base))

    def ring(front):
        import math
        rcx, rcy = pcx, pcy + 3
        rx, ry = 106, 21
        for a in range(0, 1440):
            ang = a * math.pi / 720.0
            if (math.sin(ang) > 0) != front:
                continue
            x = rcx + int(rx * math.cos(ang))
            y = rcy + int(ry * math.sin(ang))
            cv.set(x, y, 19 if front else 18)
            if front:
                cv.set(x, y - 1, 6)
            else:
                cv.set(x, y + 1, 10)

    ring(False)
    # звёзды
    for sx, sy in ((420, 16), (446, 62), (596, 18), (620, 66), (392, 44), (462, 10)):
        cv.set(sx, sy, 6)
    # передняя дуга кольца
    ring(True)
    return cv


# --- иконки -----------------------------------------------------------------
def icon_base(w=16, h=16):
    return Canvas(w, h, T)


def frame_bevel(cv, x, y, w, h, light=6, dark=3):
    cv.hline(x, x + w - 1, y, light)
    cv.vline(x, y, y + h - 1, light)
    cv.hline(x, x + w - 1, y + h - 1, dark)
    cv.vline(x + w - 1, y, y + h - 1, dark)


def ic_calendar():
    cv = icon_base()
    cv.rect(1, 2, 14, 13, 6)
    frame_bevel(cv, 1, 2, 14, 13)
    cv.rect(2, 3, 12, 4, 17)
    cv.rect(2, 7, 12, 7, 21)
    for gy in range(3):
        for gx in range(3):
            cv.rect(3 + gx * 4, 8 + gy * 2 + gy // 2, 2, 2, 4)
    cv.set(3, 1, 3)
    cv.set(12, 1, 3)
    return cv


def ic_sun():
    cv = icon_base()
    cv.ellipse_fill(8, 8, 4, 4, 14)
    cv.ellipse_fill(7, 7, 2, 2, 22)
    for x, y in ((8, 1), (8, 15), (1, 8), (15, 8), (3, 3), (13, 3), (3, 13), (13, 13)):
        cv.set(x, y, 15)
        cv.set(x + (1 if x < 8 else -1), y, 15)
    return cv


def ic_cloud():
    cv = icon_base()
    cv.ellipse_fill(7, 10, 6, 4, 6)
    cv.ellipse_fill(10, 8, 4, 4, 6)
    cv.ellipse_fill(7, 11, 6, 3, 8)
    cv.ellipse_fill(10, 10, 4, 3, 8)
    return cv


def ic_alarm():
    cv = icon_base()
    cv.ellipse_fill(8, 9, 6, 6, 21)
    cv.ellipse_fill(8, 9, 6, 6, 4)
    cv.ellipse_fill(8, 9, 5, 5, 21)
    cv.vline(8, 5, 9, 3)
    cv.vline(8, 9, 11, 3)
    cv.vline(10, 8, 8, 3)
    cv.rect(2, 2, 3, 2, 4)
    cv.rect(11, 2, 3, 2, 4)
    cv.vline(3, 3, 4, 4)
    cv.vline(12, 3, 4, 4)
    cv.rect(6, 14, 5, 1, 3)
    return cv


def ic_disc():
    cv = icon_base()
    cv.ellipse_fill(8, 8, 7, 7, 4)
    cv.ellipse_fill(8, 8, 6, 6, 5)
    cv.ellipse_fill(8, 8, 4, 4, 6)
    cv.ellipse_fill(8, 8, 3, 3, 5)
    cv.ellipse_fill(8, 8, 1, 1, 4)
    cv.set(4, 5, 6)
    cv.set(5, 4, 6)
    return cv


def ic_home():
    cv = icon_base()
    for i in range(6):
        cv.hline(8 - i, 8 + i, 2 + i, 4)
    cv.rect(2, 7, 12, 8, 5)
    frame_bevel(cv, 2, 7, 12, 8)
    cv.rect(5, 10, 6, 5, 21)
    cv.rect(9, 13, 2, 2, 3)
    cv.vline(8, 10, 14, 3)
    cv.hline(5, 10, 12, 3)
    cv.rect(7, 7, 2, 3, 3)
    return cv


def ic_news():
    cv = icon_base()
    cv.rect(2, 3, 12, 11, 6)
    frame_bevel(cv, 2, 3, 12, 11)
    cv.rect(3, 4, 10, 3, 4)
    for y in (8, 10, 12):
        cv.hline(3, 11, y, 4)
    cv.set(3, 12, 4)
    return cv


def ic_system():
    cv = icon_base()
    cv.rect(2, 3, 12, 8, 5)
    frame_bevel(cv, 2, 3, 12, 8)
    cv.rect(3, 4, 10, 6, 1)
    cv.rect(4, 5, 8, 4, 18)
    cv.hline(4, 11, 5, 19)
    cv.rect(6, 11, 4, 2, 5)
    cv.rect(3, 13, 10, 2, 5)
    cv.rect(4, 13, 2, 1, 21)
    return cv


def ic_play():
    cv = icon_base()
    for i in range(8):
        cv.vline(5 + i // 1, 4 + i // 2, 11 - i // 2, 3 if i % 3 == 0 else 0)
    for i in range(8):
        cv.vline(5 + i, 4 + i // 2, 11 - i // 2, 3)
    return cv


def ic_pause():
    cv = icon_base()
    cv.rect(4, 3, 3, 10, 3)
    cv.rect(9, 3, 3, 10, 3)
    return cv


def ic_prev():
    cv = icon_base()
    cv.rect(3, 3, 2, 10, 3)
    for i in range(7):
        cv.vline(12 - i, 3 + i // 2, 12 - i // 2, 3)
    return cv


def ic_next():
    cv = icon_base()
    cv.rect(11, 3, 2, 10, 3)
    for i in range(7):
        cv.vline(3 + i, 3 + i // 2, 12 - i // 2, 3)
    return cv


def ic_dot_ok():
    cv = icon_base()
    cv.ellipse_fill(8, 8, 5, 5, 3)
    cv.ellipse_fill(8, 8, 4, 4, 23)
    cv.ellipse_fill(8, 8, 3, 3, 16)
    cv.set(6, 6, 6)
    return cv


def ic_dot_off():
    cv = icon_base()
    cv.ellipse_fill(8, 8, 5, 5, 3)
    cv.ellipse_fill(8, 8, 4, 4, 30)
    cv.ellipse_fill(8, 8, 3, 3, 4)
    cv.set(6, 6, 5)
    return cv


def ic_globe():
    cv = icon_base()
    cv.ellipse_fill(8, 8, 7, 7, 26)
    cv.ellipse_fill(7, 7, 4, 3, 18)
    cv.vline(8, 1, 15, 19)
    cv.hline(1, 15, 8, 19)
    cv.ellipse_fill(8, 8, 7, 3, 19)
    cv.ellipse_fill(8, 8, 3, 7, 19)
    return cv


def ic_note():
    cv = icon_base()
    cv.rect(1, 1, 14, 14, 22)
    frame_bevel(cv, 1, 1, 14, 14, light=6, dark=15)
    for y in (4, 6, 8, 10, 12):
        cv.hline(3, 10 if y != 8 else 12, y, 24)
    return cv


# --- крупная погодная иконка (солнце из-за облака) --------------------------
def make_weather():
    cv = Canvas(64, 48, T)
    cv.ellipse_fill(40, 18, 13, 13, 15)
    cv.ellipse_fill(40, 18, 11, 11, 14)
    cv.ellipse_fill(37, 15, 5, 5, 22)
    for d in range(0, 360, 45):
        import math
        x = 40 + int(20 * math.cos(d * 3.14159 / 180))
        y = 18 + int(20 * math.sin(d * 3.14159 / 180))
        cv.rect(x - 1, y - 1, 2, 2, 15)
    # облако
    for ox, oy, rx, ry in ((0, 0, 17, 9), (14, -5, 11, 8), (-15, -2, 10, 7)):
        cv.ellipse_fill(22 + ox, 34 + oy, rx, ry, 6)
    for ox, oy, rx, ry in ((0, 2, 17, 8), (14, -3, 11, 7), (-15, 0, 10, 6)):
        cv.ellipse_fill(22 + ox, 34 + oy, rx, ry, 21)
    for ox, oy, rx, ry in ((0, 5, 16, 6), (13, 0, 10, 5), (-14, 3, 9, 4)):
        cv.ellipse_fill(22 + ox, 34 + oy, rx, ry, 8)
    return cv


# --- иконки макросов 24x24 ---------------------------------------------------
def mw_base():
    return Canvas(24, 24, T)


def mw_tiles(cv):
    cv.rect(0, 0, 24, 24, 5)
    frame_bevel(cv, 0, 0, 24, 24)
    cv.rect(1, 1, 22, 22, 21)


def mw_play():
    cv = mw_base()
    mw_tiles(cv)
    for i in range(0, 11):
        cv.vline(8 + i, 6 + i, 18 - i, 16)
    return cv


def mw_browser():
    cv = mw_base()
    mw_tiles(cv)
    cv.rect(3, 5, 18, 15, 6)
    frame_bevel(cv, 3, 5, 18, 15)
    cv.rect(4, 6, 16, 3, 1)
    cv.rect(4, 9, 16, 10, 7)
    cv.ellipse_fill(12, 13, 6, 4, 26)
    cv.ellipse_fill(12, 13, 6, 3, 18)
    cv.hline(6, 18, 13, 7)
    # курсор
    cv.rect(14, 12, 1, 6, 3)
    cv.rect(15, 12, 3, 1, 3)
    cv.rect(15, 13, 1, 2, 3)
    return cv


def mw_music():
    cv = mw_base()
    mw_tiles(cv)
    cv.vline(10, 6, 15, 3)
    cv.vline(11, 6, 15, 3)
    cv.rect(11, 6, 5, 2, 3)
    cv.ellipse_fill(12, 15, 4, 3, 3)
    cv.ellipse_fill(12, 15, 2, 1, 4)
    cv.hline(16, 18, 4, 3)
    return cv


def mw_term():
    cv = mw_base()
    mw_tiles(cv)
    cv.rect(3, 4, 18, 16, 3)
    cv.rect(4, 5, 16, 14, 0)
    cv.set(6, 8, 16)
    cv.set(7, 9, 16)
    cv.set(8, 8, 16)
    cv.hline(10, 14, 10, 16)
    cv.vline(6, 12, 12, 16)
    cv.hline(7, 9, 12, 16)
    cv.rect(4, 15, 16, 4, 2)
    return cv


def mw_lamp():
    cv = mw_base()
    mw_tiles(cv)
    cv.ellipse_fill(12, 10, 6, 6, 15)
    cv.ellipse_fill(12, 10, 4, 4, 14)
    cv.rect(9, 16, 6, 2, 4)
    cv.hline(9, 14, 18, 3)
    for x, y in ((12, 2), (5, 5), (19, 5), (3, 10), (21, 10)):
        cv.set(x, y, 15)
    return cv


def mw_lock():
    cv = mw_base()
    mw_tiles(cv)
    cv.rect(6, 10, 12, 10, 4)
    frame_bevel(cv, 6, 10, 12, 10)
    cv.vline(9, 5, 10, 4)
    cv.vline(14, 5, 10, 4)
    cv.hline(9, 14, 4, 4)
    cv.rect(11, 13, 2, 4, 3)
    return cv


def mw_note():
    cv = mw_base()
    mw_tiles(cv)
    cv.rect(4, 4, 16, 16, 6)
    frame_bevel(cv, 4, 4, 16, 16)
    for y in (8, 11, 14):
        cv.hline(6, 14, y, 8)
    cv.hline(6, 17, 17, 8)
    return cv


# --- цифры будильника -------------------------------------------------------
# Маленький исходный растр для окна будильника.
DIGIT5 = {
    "0": [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "1": ["..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."],
    "2": [".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"],
    "3": ["####.", "....#", "....#", ".###.", "....#", "....#", "####."],
    "4": ["#..#.", "#..#.", "#..#.", "#####", "...#.", "...#.", "...#."],
    "5": ["#####", "#....", "#....", "####.", "....#", "#...#", ".###."],
    "6": [".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."],
    "7": ["#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."],
    "8": [".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."],
    "9": [".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."],
    ":": [".....", "..#..", "..#..", ".....", "..#..", "..#..", "....."],
    "-": [".....", ".....", ".....", "#####", ".....", ".....", "....."],
}

DIG_INK = 2      # тёмно-синий
DIG_TEX = 31     # крупа внутри штриха


def make_digit(ch, scale, shear):
    """Символ 5x7 в масштабе scale с наклоном shear пикселей на всю высоту.

    Пустые колонки по краям обрезаются, поэтому цифры получают естественную
    пропорциональную ширину: «1» уже, чем «8». Высота у всех глифов общая,
    иначе цифры прыгали бы по вертикали.
    """
    if ch == ":":
        rows = [".", "#", "#", ".", "#", "#", "."]
    else:
        rows = DIGIT5[ch]
    cols = len(rows[0])
    w = cols * scale + shear
    h = 7 * scale
    cv = Canvas(w, h, T)
    for gy, row in enumerate(rows):
        for gx, c in enumerate(row):
            if c != "#":
                continue
            # верх строки сдвинут вправо сильнее нижнего — курсив
            shift = (7 - 1 - gy) * shear // 6
            for sy in range(scale):
                for sx in range(scale):
                    px = gx * scale + sx + shift
                    py = gy * scale + sy
                    # диагональная крупа, как на референсе
                    col = DIG_TEX if ((px * 2 + py * 3) % 19) == 0 else DIG_INK
                    cv.set(px, py, col)

    left, right = w, -1
    for y in range(h):
        for x in range(w):
            if cv.px[y * w + x] != T:
                if x < left:
                    left = x
                if x > right:
                    right = x
    if right < 0:
        return Canvas(scale, h, T)

    pad = scale // 2
    out = Canvas(right - left + 1 + 2 * pad, h, T)
    for y in range(h):
        for x in range(left, right + 1):
            c = cv.px[y * w + x]
            if c != T:
                out.set(pad + x - left, y, c)
    return out


def digit_assets(prefix, scale, shear):
    out = []
    for ch, name in zip("0123456789:-",
                        ["0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "colon", "dash"]):
        out.append(("%s_%s" % (prefix, name), make_digit(ch, scale, shear)))
    return out


# --- металлическая шкала часов ---------------------------------------------
CLOCK_SEGMENTS = ("abcdef", "bc", "abdeg", "abcdg", "bcfg",
                  "acdfg", "acdefg", "abc", "abcdefg", "abcdfg")


def clock_grid(ch, seconds):
    """Фиксированная пиксельная сетка, зеркальная по обеим осям ячейки."""
    if seconds:
        width, height = 32, 37
        left, top, thickness, corner = 4, 2, 6, 2
        center_top, shaft_top, shaft_end = 16, 7, 16
        colon_width, colon_edge, colon_bottom = 11, 7, 13
        one_left, one_cap, one_base = 13, 12, 9
    else:
        width, height = 42, 54
        left, top, thickness, corner = 5, 3, 8, 2
        center_top, shaft_top, shaft_end = 23, 10, 24
        colon_width, colon_edge, colon_bottom = 13, 13, 20
        one_left, one_cap, one_base = 17, 16, 11
    right, bottom = width - 1 - left, height - 1 - top
    horizontal_inset = left + thickness // 2
    if ch == ":":
        width = colon_width
        rects = [(2, colon_edge, width - 3, colon_bottom),
                 (2, height - 1 - colon_bottom, width - 3, height - 1 - colon_edge)]
    elif ch == "1":
        rects = [(one_left, top + 1, width - 1 - one_left, bottom - 1),
                 (one_cap, top, width - 1 - one_cap, top + thickness - 3),
                 (one_base, bottom - thickness + 3, width - 1 - one_base, bottom)]
    else:
        lower_top, lower_end = height - 1 - shaft_end, height - 1 - shaft_top
        start, end = horizontal_inset, width - 1 - horizontal_inset
        segments = {
            "a": (start, top, end, top + thickness - 1),
            "b": (right - thickness + 1, shaft_top, right, shaft_end),
            "c": (right - thickness + 1, lower_top, right, lower_end),
            "d": (start, bottom - thickness + 1, end, bottom),
            "e": (left, lower_top, left + thickness - 1, lower_end),
            "f": (left, shaft_top, left + thickness - 1, shaft_end),
            "g": (start, center_top, end, height - 1 - center_top),
        }
        rects = [segments[key] for key in ("g" if ch == "-" else CLOCK_SEGMENTS[int(ch)])]
    return width, height, corner, rects


def make_chrome_digit(ch, seconds):
    width, height, corner, rects = clock_grid(ch, seconds)
    mask = set()
    for left, top, right, bottom in rects:
        for y in range(top, bottom + 1):
            inset = max(0, corner - min(y - top, bottom - y))
            mask.update((x, y) for x in range(left + inset, right - inset + 1))
    cv = Canvas(width, height, T)
    for x, y in mask:
        cv.set(x - 1, y, 2)
        cv.set(x + 1, y, 2)
        cv.set(x, y - 1, 2)
        cv.set(x, y + 1, 2)
    for x, y in mask:
        if (x, y - 1) not in mask:
            color = 6
        elif (x, y + 1) not in mask:
            color = 20
        elif (x - 1, y) not in mask or (x + 1, y) not in mask:
            color = 19
        else:
            color = 10
        cv.set(x, y, color)
    return cv


def chrome_assets(prefix, seconds=False):
    names = "0 1 2 3 4 5 6 7 8 9 colon dash".split()
    return [(f"{prefix}_{name}", make_chrome_digit(ch, seconds))
            for ch, name in zip("0123456789:-", names)]


def make_clock_face():
    cv = Canvas(316, 86, 8)
    cv.rect(0, 63, cv.w, 23, 7)
    for offset in range(145):
        rise = isqrt((144 * 144 - offset * offset) * 17 * 17) // 144
        for x in (157 - offset, 158 + offset):
            cv.set(x, 29 - rise, 19)
            cv.set(x, 29 + rise, 19)
    return cv


# --- сохранение --------------------------------------------------------------
def rle_encode(cv):
    data = cv.px
    out = []
    i = 0
    n = len(data)
    while i < n:
        v = data[i]
        run = 1
        while i + run < n and data[i + run] == v and run < 255:
            run += 1
        out.append(run)
        out.append(v & 0xFF)
        i += run
    return out


def save_png(cv, name):
    from PIL import Image
    img = Image.new("RGBA", (cv.w, cv.h), (0, 0, 0, 0))
    pix = img.load()
    for y in range(cv.h):
        for x in range(cv.w):
            c = cv.px[y * cv.w + x]
            if c == T:
                pix[x, y] = (0, 0, 0, 0)
            else:
                r, g, b = PALETTE[c]
                pix[x, y] = (r, g, b, 255)
    OUT_PNG.mkdir(parents=True, exist_ok=True)
    path = OUT_PNG / f"{name}.png"
    img.save(path)
    return path


def emit(assets):
    lines = []
    lines.append("/* Generated by tools/art/generate_assets.py. Do not edit by hand. */")
    lines.append("#ifndef AMITY_ASSETS_H")
    lines.append("#define AMITY_ASSETS_H")
    lines.append("")
    lines.append("#define AMITY_PALETTE_COUNT %d" % len(PALETTE))
    lines.append("static const unsigned char amity_palette[AMITY_PALETTE_COUNT][3] = {")
    for i in range(0, len(PALETTE), 6):
        chunk = ", ".join("{%d,%d,%d}" % c for c in PALETTE[i:i + 6])
        lines.append("  " + chunk + ("," if i + 6 < len(PALETTE) else ""))
    lines.append("};")
    lines.append("")
    lines.append("typedef struct { const unsigned char *rle; int w, h, len; } AmityImage;")
    lines.append("")
    for name, cv in assets:
        data = rle_encode(cv)
        lines.append("static const unsigned char img_%s_rle[%d] = {" % (name, len(data)))
        for i in range(0, len(data), 24):
            lines.append("  " + ",".join(str(b) for b in data[i:i + 24]) + ",")
        lines.append("};")
        lines.append("")
    lines.append("static const AmityImage amity_images[] = {")
    for name, cv in assets:
        data = rle_encode(cv)
        lines.append('  { img_%s_rle, %d, %d, %d },' % (name, cv.w, cv.h, len(data)))
    lines.append("};")
    lines.append("")
    for i, (name, _) in enumerate(assets):
        lines.append("#define AMITY_IMG_%s %d" % (name.upper(), i))
    lines.append("")
    for family in ("dig_big", "dig_sm", "dig_sec"):
        if (family + "_0") in [n for n, _ in assets]:
            first = [n for n, _ in assets].index(family + "_0")
            lines.append("#define AMITY_IMG_%s_FIRST %d" % (family.upper(), first))
    lines.append("")
    lines.append("#endif")
    OUT_HDR.parent.mkdir(parents=True, exist_ok=True)
    OUT_HDR.write_text("\n".join(lines), encoding="ascii")


def main():
    assets = [
        ("banner", make_banner()),
        ("weather", make_weather()),
        ("cal", ic_calendar()),
        ("sun", ic_sun()),
        ("cloud", ic_cloud()),
        ("alarm", ic_alarm()),
        ("disc", ic_disc()),
        ("home", ic_home()),
        ("news", ic_news()),
        ("system", ic_system()),
        ("play", ic_play()),
        ("pause", ic_pause()),
        ("prev", ic_prev()),
        ("next", ic_next()),
        ("dot_ok", ic_dot_ok()),
        ("dot_off", ic_dot_off()),
        ("globe", ic_globe()),
        ("note", ic_note()),
        ("mw_play", mw_play()),
        ("mw_browser", mw_browser()),
        ("mw_music", mw_music()),
        ("mw_term", mw_term()),
        ("mw_lamp", mw_lamp()),
        ("mw_lock", mw_lock()),
        ("mw_note", mw_note()),
    ]
    assets += chrome_assets("dig_big")
    assets += digit_assets("dig_sm", 6, 3)
    assets += chrome_assets("dig_sec", seconds=True)
    assets += [("clock_face", make_clock_face())]
    for name, cv in assets:
        save_png(cv, name)
    emit(assets)
    print("assets: %d, header: %s" % (len(assets), OUT_HDR))


if __name__ == "__main__":
    main()
