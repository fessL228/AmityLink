"""Копия исходников в ANSI (CP1251) для сборки Visual C++ 6.0.

Сам проект хранится в UTF-8, чтобы его одинаково понимали редакторы и
современный компилятор. Visual C++ 6.0 про UTF-8 не знает и читает файл
в системной кодировке, поэтому перед сборкой на Windows 95 исходники
копируются в build/vc6/src уже в CP1251.

    python tools/vc6_to_ansi.py
"""
import glob
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "tablet", "src")
DST = os.path.join(ROOT, "build", "vc6", "src")


def main():
    if not os.path.isdir(DST):
        os.makedirs(DST)
    count = 0
    for path in sorted(glob.glob(os.path.join(SRC, "*"))):
        name = os.path.basename(path)
        if not name.lower().endswith((".c", ".cpp", ".h", ".rc", ".def")):
            continue
        raw = open(path, "rb").read()
        if raw.startswith(b"\xef\xbb\xbf"):
            raw = raw[3:]
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            text = raw.decode("cp1251")
        try:
            out = text.replace("\r\n", "\n").replace("\n", "\r\n").encode("cp1251")
        except UnicodeEncodeError as error:
            raise SystemExit(f"{path}: cannot convert to CP1251: {error}") from error
        open(os.path.join(DST, name), "wb").write(out)
        count += 1
    print("vc6 sources: %d -> %s" % (count, DST))


if __name__ == "__main__":
    main()
