#!/usr/bin/env python3
"""Собирает кадры BMP от preview.exe в PNG для просмотра.

PNG нужен только для ревью: клиент на планшете работает с теми же пикселями
через GDI, поэтому масштабирование 1:1 без сглаживания.
"""
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "build" / "preview"
DST = ROOT / "references" / "generated"


def main():
    DST.mkdir(parents=True, exist_ok=True)
    for bmp in sorted(SRC.glob("preview_*.bmp")):
        img = Image.open(bmp).convert("RGB")
        out = DST / (bmp.stem + ".png")
        img.save(out)
        print("%s -> %s %dx%d" % (bmp.name, out.name, img.width, img.height))


if __name__ == "__main__":
    main()
