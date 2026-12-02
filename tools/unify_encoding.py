"""Приводит исходники к UTF-8 без BOM.

Visual C++ 6.0 читает исходники в ANSI-кодировке, но русский текст в коде
хранится не литералами, а escape-последовательностями CP1251 из
amity_strings.h, поэтому кодировка файла влияет только на комментарии.
Для сборки под VC6 предназначен tools/vc6_to_ansi.py.

Изменённые файлы заменяются атомарно, после успешной записи временной копии.
Пустые файлы не перезаписываются.
"""
import glob
import os
from pathlib import Path
from tempfile import NamedTemporaryFile

for path in sorted(glob.glob("tablet/src/*.cpp") + glob.glob("tablet/src/*.h")
                   + glob.glob("tools/preview/*.cpp") + glob.glob("tools/proto_test/*.cpp")
                   + glob.glob("tools/net_test/*.cpp") + glob.glob("tools/alarm_test/*.cpp")
                   + glob.glob("tools/notes_test/*.cpp")):
    original = Path(path).read_bytes()
    if not original:
        print("%-32s EMPTY — файл оставлен как есть" % path)
        continue
    raw = original
    if raw.startswith(b"\xef\xbb\xbf"):
        raw = raw[3:]
    try:
        text = raw.decode("utf-8")
        enc = "utf-8"
    except UnicodeDecodeError:
        text = raw.decode("cp1251")
        enc = "cp1251 -> utf-8"
    text = text.replace("\r\n", "\n").replace("\n", "\r\n")
    data = text.encode("utf-8")
    if data != original:
        temp = None
        try:
            with NamedTemporaryFile(dir=Path(path).parent, delete=False) as stream:
                temp = Path(stream.name)
                stream.write(data)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temp, path)
        finally:
            if temp is not None:
                temp.unlink(missing_ok=True)
    print("%-32s %s" % (path, enc))
