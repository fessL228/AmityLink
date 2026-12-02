"""Приводит исходники к UTF-8 без BOM.

Visual C++ 6.0 читает исходники в ANSI-кодировке, но русский текст в коде
хранится не литералами, а escape-последовательностями CP1251 из
amity_strings.h, поэтому кодировка файла влияет только на комментарии.
Для сборки под VC6 предназначен tools/vc6_to_ansi.py.
"""
import glob
import sys

for path in sorted(glob.glob("tablet/src/*.cpp") + glob.glob("tablet/src/*.h")
                   + glob.glob("tools/preview/*.cpp") + glob.glob("tools/proto_test/*.cpp")
                   + glob.glob("tools/net_test/*.cpp") + glob.glob("tools/alarm_test/*.cpp")
                   + glob.glob("tools/notes_test/*.cpp")):
    raw = open(path, "rb").read()
    if raw.startswith(b"\xef\xbb\xbf"):
        raw = raw[3:]
    try:
        text = raw.decode("utf-8")
        enc = "utf-8"
    except UnicodeDecodeError:
        text = raw.decode("cp1251")
        enc = "cp1251 -> utf-8"
    text = text.replace("\r\n", "\n").replace("\n", "\r\n")
    open(path, "wb").write(text.encode("utf-8"))
    print("%-32s %s" % (path, enc))
