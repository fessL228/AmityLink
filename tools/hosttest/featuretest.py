"""Проверка расширения протокола на отдельном экземпляре хоста и локальных источниках."""

import argparse
import datetime as dt
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import socket
import struct
import tempfile
import threading
import time

from hosttest import HOST, HostProcess, LineReader, port_is_open


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind((HOST, 0))
        return probe.getsockname()[1]


def calendar(*events):
    return "\r\n".join(("BEGIN:VCALENDAR", "VERSION:2.0", "PRODID:-//AmityLink//Test//RU",
                        *events, "END:VCALENDAR", ""))


def event(uid, start, title, *more):
    return "\r\n".join(("BEGIN:VEVENT", "DTSTAMP:20261001T000000Z", f"UID:{uid}",
                        f"DTSTART;VALUE=DATE:{start}", f"SUMMARY:{title}", *more, "END:VEVENT"))


class Fixtures(BaseHTTPRequestHandler):
    files = {
        "/news": """<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0"><channel><title>Тестовая лента</title>
<item><title>Новость AmityLink</title><guid>amity-rss-1</guid>
<pubDate>Tue, 01 Dec 2026 12:00:00 GMT</pubDate></item></channel></rss>""",
        "/calendar-a.ics": calendar(
            event("series@amity", "20261201", "Серия", "RRULE:FREQ=DAILY;COUNT=7",
                  "EXDATE;VALUE=DATE:20261203"),
            event("series@amity", "20261208", "Перенос", "RECURRENCE-ID;VALUE=DATE:20261204"),
            event("series@amity", "20261205", "Отмена", "RECURRENCE-ID;VALUE=DATE:20261205",
                  "STATUS:CANCELLED"),
            *(event(f"page-{i}@amity", "20261202", f"Событие {i:02}") for i in range(12)),
            event("overlap@amity", "20261130", "Многодневное", "DTEND;VALUE=DATE:20261203"),
        ),
        "/calendar-b.ics": calendar(event("second@amity", "20261202", "Второй календарь")),
    }

    def do_GET(self):
        if self.path not in self.files:
            self.send_error(404)
            return
        payload = self.files[self.path].encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/rss+xml" if self.path == "/news" else "text/calendar")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *_):
        pass


def send(sock, line):
    sock.sendall(line.encode("cp1251") + b"\r\n")


def connect(port, client_version):
    sock = socket.create_connection((HOST, port), timeout=3)
    reader = LineReader(sock)
    send(sock, f"HELLO|AMITY-VP|1|{client_version}")
    try:
        welcome = reader.read_line(5)
        assert welcome.startswith("WELCOME|AmityLink|1|"), welcome
        return sock, reader
    except BaseException:
        sock.close()
        raise


def day_events(sock, reader, day, offset=0):
    send(sock, f"CAL_EVENTS_REQ|2026|12|{day}|{offset}")
    header = reader.read_until(lambda line: line.startswith(f"CAL_EVENTS_BEGIN|2026|12|{day}|{offset}|"), 6)
    seen = []
    reader.read_until(lambda line: line == "CAL_EVENTS_END", 6, seen)
    items = [line.removeprefix("CAL_EVENT|") for line in seen if line.startswith("CAL_EVENT|")]
    return int(header.rsplit("|", 1)[1]), items


def test_calendar(sock, reader):
    deadline = time.monotonic() + 20
    while True:
        total, page_1 = day_events(sock, reader, 2)
        if total == 15 or time.monotonic() >= deadline:
            break
        time.sleep(0.3)
    assert total == 15 and len(page_1) == 8, (total, page_1)
    total, page_2 = day_events(sock, reader, 2, 8)
    expected = {"Серия", "Второй календарь", "Многодневное"} | {f"Событие {i:02}" for i in range(12)}
    assert total == 15 and len(page_2) == 7 and set(page_1 + page_2) == expected, (page_1, page_2)
    assert day_events(sock, reader, 3) == (0, [])
    assert day_events(sock, reader, 4) == (0, [])
    assert day_events(sock, reader, 5) == (0, [])
    assert day_events(sock, reader, 8) == (1, ["Перенос"])
    print("OK: два календаря, повторения, исключения, перенос, многодневное событие и страницы 8+7")


def test_note(sock, reader, directory):
    send(sock, "NOTE_BEGIN|700")
    send(sock, "NOTE_DATA|700|0|" + "00" * 160)
    send(sock, "NOTE_END|700")
    result = reader.read_until(lambda line: line.startswith("NOTE_RESULT|700|"), 5)
    assert result.startswith("NOTE_RESULT|700|error|"), result
    assert list(directory.rglob("*.png")) == []
    send(sock, "NOTE_BEGIN|701")
    for index in range(50):
        chunk = bytes((0x80,)) + bytes(159) if index == 0 else bytes(160)
        send(sock, f"NOTE_DATA|701|{index}|{chunk.hex()}")
    send(sock, "NOTE_END|701")
    result = reader.read_until(lambda line: line.startswith("NOTE_RESULT|701|"), 5)
    assert result.startswith("NOTE_RESULT|701|ok|"), result
    images = list(directory.rglob("*.png"))
    assert len(images) == 1, images
    png = images[0].read_bytes()
    assert png[:16] == b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR" and struct.unpack(">II", png[16:24]) == (320, 200)
    print("OK: неполная заметка отклонена; полная сохранена как PNG 320×200")


def test_feature_stream(reader):
    assert reader.read_line(6) == "FEATURE|1", "ожидалось FEATURE сразу после WELCOME"
    pending = {"weather", "music", "news"}
    in_batch = False
    fixture_seen = False
    deadline = time.monotonic() + 25
    while pending:
        remaining = deadline - time.monotonic()
        assert remaining > 0, pending
        line = reader.read_line(remaining)
        assert not line.startswith("FILES|"), line
        if line.startswith("WX|"):
            pending.discard("weather")
        elif line.startswith("PLAYBACK|"):
            pending.discard("music")
        elif line == "NEWS_BEGIN":
            in_batch = True
            fixture_seen = False
        elif line.startswith("NEWS_ITEM|Новость AmityLink|Тестовая лента|"):
            assert in_batch
            fixture_seen = True
        elif line == "NEWS_END":
            assert in_batch
            if fixture_seen:
                pending.discard("news")
            in_batch = False


def test_host(exe, work, fixtures):
    installation = work / "host"
    shutil.copytree(exe.parent, installation)
    port = free_port(socket.SOCK_STREAM)
    base = f"http://{HOST}:{fixtures.server_port}"
    notes = installation / "Notes"
    (installation / "settings.json").write_text(json.dumps({
        "tcpPort": port,
        "discoveryPort": free_port(socket.SOCK_DGRAM),
        "calendar": {"icsUrl": f"{base}/calendar-a.ics\n{base}/calendar-b.ics"},
        "rss": {"feeds": [f"{base}/news"]},
        "notes": {"directory": str(notes)},
    }), encoding="utf-8")
    host = HostProcess(str(installation / exe.name))
    try:
        deadline = time.monotonic() + 15
        while not port_is_open(port):
            if host.proc.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError("Тестовый хост не открыл TCP-порт")
            time.sleep(0.15)
        old, old_reader = connect(port, 101)
        with old:
            received = []
            old_reader.read_until(lambda line: line == "MACROS_END", 6, received)
            send(old, "PING|101|0")
            old_reader.read_until(lambda line: line.startswith("PONG|101|"), 6, received)
            assert any(line.startswith("TIME|") for line in received), received
            assert not any(line.startswith(("FEATURE|", "FILES|", "WX|", "NEWS_", "PLAYBACK|")) for line in received), received
        print("OK: клиент 101 получает старый протокол")
        new, reader = connect(port, 102)
        with new:
            test_feature_stream(reader)
            print("OK: клиент 102 получает признак поддержки, погоду, состояние музыки и RSS")
            test_calendar(new, reader)
            test_note(new, reader, notes)
        for version in (103, 104):
            files, reader = connect(port, version)
            with files:
                reader.read_until(lambda line: line == "FILES|1", 6)
        print("OK: FILES|1 у клиентов 103 и 104")
    except Exception:
        print(host.tail(55))
        raise
    finally:
        host.stop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True, help="собранный AmityLink.Host.exe")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="amity-featuretest-") as folder:
        with ThreadingHTTPServer((HOST, 0), Fixtures) as fixtures:
            thread = threading.Thread(target=fixtures.serve_forever, daemon=True)
            thread.start()
            try:
                test_host(args.exe.resolve(strict=True), Path(folder), fixtures)
            finally:
                fixtures.shutdown()
                thread.join()


if __name__ == "__main__":
    main()
