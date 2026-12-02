#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Автотест Windows-хоста AmityLink в режиме --headless.

Только стандартная библиотека Python. Проверяет:
  * UDP-поиск хоста на 47890;
  * HELLO/WELCOME и TIME на TCP 47891;
  * CAL_REQ -> CAL_BEGIN ... CAL_END;
  * неизвестный MACRO -> MACRO_RESULT|...|error|...;
  * PING -> PONG;
  * завершение процесса хоста.

Запуск из корня проекта:
    python tools/hosttest/hosttest.py
"""

import argparse
import os
import re
import signal
import socket
import subprocess
import sys
import threading
import time

HOST = "127.0.0.1"
DISCOVERY_PORT = 47890
TCP_PORT = 47891
CREATE_NEW_PROCESS_GROUP = 0x00000200
EXE_RELATIVE = os.path.join("host", "AmityLink.Host", "bin", "Debug",
                             "net9.0-windows10.0.19041.0", "AmityLink.Host.exe")

RESULTS = []


def check(name, ok, detail=""):
    RESULTS.append((name, ok, detail))
    prefix = "OK   " if ok else "FAIL "
    text = "[%s] %s" % (prefix, name)
    if detail:
        text += " — " + detail
    print(text)
    return ok


def port_is_open(port, timeout=0.4):
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.settimeout(timeout)
    try:
        probe.connect((HOST, port))
        return True
    except OSError:
        return False
    finally:
        probe.close()


def udp_discover(timeout=0.6):
    client = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    client.settimeout(timeout)
    try:
        client.bind(("", 0))
        client.sendto(b"AMITY-DISCOVER|1", (HOST, DISCOVERY_PORT))
        data, _address = client.recvfrom(2048)
        return data
    finally:
        client.close()


class LineReader(object):
    """Читает строки протокола, завершённые CRLF, из TCP-сокета."""

    def __init__(self, sock):
        self.sock = sock
        self.buffer = b""

    def read_line(self, timeout):
        deadline = time.time() + timeout
        while b"\r\n" not in self.buffer:
            left = deadline - time.time()
            if left <= 0:
                raise TimeoutError("не дождались строки за %.1f с" % timeout)
            self.sock.settimeout(left)
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout:
                raise TimeoutError("нет данных за %.1f с" % timeout)
            if not chunk:
                raise ConnectionError("соединение закрыто хостом")
            self.buffer += chunk

        raw, self.buffer = self.buffer.split(b"\r\n", 1)
        return raw.decode("cp1251", errors="replace")

    def read_until(self, predicate, timeout, collected=None):
        deadline = time.time() + timeout
        seen = []
        while True:
            left = deadline - time.time()
            if left <= 0:
                raise TimeoutError("не дождались нужной строки; получено: %s" % seen)
            line = self.read_line(left)
            if predicate(line):
                if collected is not None:
                    collected.extend(seen)
                return line
            seen.append(line)


class HostProcess(object):
    def __init__(self, exe):
        self.output = []
        self.graceful = False
        self.proc = subprocess.Popen(
            [exe, "--headless"],
            cwd=os.path.dirname(exe),
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            creationflags=CREATE_NEW_PROCESS_GROUP,
        )
        self._thread = threading.Thread(target=self._read_output, daemon=True)
        self._thread.start()

    def _read_output(self):
        try:
            for raw in self.proc.stdout:
                self.output.append(raw.decode("utf-8", errors="replace").rstrip())
        except Exception:
            pass

    def tail(self, count=25):
        return "\n".join(self.output[-count:])

    def log_contains(self, text):
        return any(text in line for line in list(self.output))

    def stop(self):
        """Сначала Ctrl+Break (как Ctrl+C), при неудаче — принудительное завершение."""
        if self.proc.poll() is None:
            try:
                self.proc.send_signal(signal.CTRL_BREAK_EVENT)
                self.proc.wait(timeout=8)
                self.graceful = True
            except (OSError, ValueError, subprocess.TimeoutExpired):
                self.graceful = False

        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)

        return self.proc.returncode


def wait_for_host(host, timeout):
    deadline = time.time() + timeout
    last_error = None
    while time.time() < deadline:
        if host.proc.poll() is not None:
            raise RuntimeError("процесс хоста завершился с кодом %s" % host.proc.returncode)
        if host.log_contains("сервер не запущен"):
            raise RuntimeError("хост не смог занять порты 47890/47891 — они заняты "
                               "другим процессом:\n" + host.tail())
        try:
            reply = udp_discover()
        except (socket.timeout, OSError) as exc:
            last_error = exc
            time.sleep(0.3)
            continue

        # Убеждаемся, что ответил именно наш процесс, а не чужой сервер на тех же портах.
        for _ in range(30):
            if host.log_contains("AmityLink запущен") or host.log_contains("не удалось открыть"):
                break
            time.sleep(0.1)
        if host.log_contains("не удалось открыть") or host.log_contains("сервер не запущен"):
            raise RuntimeError("хост не смог занять порты 47890/47891 — они заняты "
                               "другим процессом:\n" + host.tail())
        return reply
    raise TimeoutError("хост не ответил на UDP-поиск: %s" % last_error)


def main():
    parser = argparse.ArgumentParser(description="Автотест хоста AmityLink (--headless)")
    parser.add_argument("--exe", default=None, help="путь к AmityLink.Host.exe")
    parser.add_argument("--timeout", type=float, default=25.0, help="ожидание старта хоста, с")
    args = parser.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    exe = args.exe or os.path.join(root, EXE_RELATIVE)
    print("Проект: %s" % root)
    print("EXE:    %s" % exe)

    if not os.path.isfile(exe):
        print("ОШИБКА: файл не найден. Сначала соберите хост:")
        print("  C:\\OpenCode\\tools\\dotnet-sdk\\dotnet.exe build host\\AmityLink.Host\\AmityLink.Host.csproj -c Debug")
        return 2

    if port_is_open(TCP_PORT):
        print("ОШИБКА: порт TCP %d уже занят (запущен другой экземпляр хоста?)." % TCP_PORT)
        print("Остановите его и повторите тест.")
        return 2

    host = HostProcess(exe)
    sock = None
    failure = None
    try:
        reply_raw = wait_for_host(host, args.timeout)
        reply = reply_raw.decode("ascii", errors="replace").strip()
        print("UDP-ответ: %r" % reply)
        match = re.match(r"^AMITY-HOST\|1\|(\d+)\|(.*)$", reply)
        check("UDP-поиск: ответ AMITY-HOST|1|47891|…",
              match is not None and match.group(1) == "47891", reply)

        sock = socket.create_connection((HOST, TCP_PORT), timeout=10)
        sock.settimeout(10)
        reader = LineReader(sock)

        sock.sendall(b"HELLO|AMITY-VP|1|1\r\n")
        welcome = reader.read_until(lambda line: line.startswith("WELCOME|"), 10)
        parts = welcome.split("|")
        check("TCP: WELCOME|AmityLink|1|…",
              len(parts) >= 5 and parts[1] == "AmityLink" and parts[2] == "1", welcome)

        time_line = reader.read_until(lambda line: line.startswith("TIME|"), 10)
        tparts = time_line.split("|")
        time_ok = len(tparts) == 5 and tparts[1].isdigit() and int(tparts[1]) > 1600000000
        check("TIME сразу после WELCOME", time_ok, time_line)

        alarm = reader.read_until(lambda line: line.startswith("ALARM|"), 10)
        check("ALARM в первичной синхронизации", len(alarm.split("|")) == 7, alarm)

        macros_begin = reader.read_until(lambda line: line.startswith("MACROS_BEGIN|"), 10)
        macro_defs = []
        while True:
            line = reader.read_until(lambda l: l.startswith("MACRO_DEF|") or l == "MACROS_END", 10)
            if line == "MACROS_END":
                break
            macro_defs.append(line)
        expected = int(macros_begin.split("|")[1])
        check("Список макросов MACROS_BEGIN … MACROS_END",
              len(macro_defs) == expected,
              "%s, MACRO_DEF: %d" % (macros_begin, len(macro_defs)))

        sock.sendall(b"CAL_REQ|2026|11\r\n")
        calendar_lines = []
        begin = reader.read_until(lambda line: line.startswith("CAL_BEGIN|"), 10, calendar_lines)
        bparts = begin.split("|")
        check("CAL_BEGIN|2026|11", len(bparts) == 3 and bparts[1] == "2026" and bparts[2] == "11", begin)

        days = []
        while True:
            line = reader.read_until(lambda l: l.startswith("CAL_DAY|") or l == "CAL_END", 10)
            if line == "CAL_END":
                break
            days.append(line)

        check("CAL_END после списка событий", True, "CAL_DAY: %d" % len(days))
        if days:
            print("      события месяца: %s" % ", ".join(days))

        sock.sendall(b"MACRO|999\r\n")
        macro = reader.read_until(lambda line: line.startswith("MACRO_RESULT|999|"), 15)
        mparts = macro.split("|")
        check("MACRO|999 -> MACRO_RESULT|999|error|…",
              len(mparts) >= 4 and mparts[2] == "error", macro)

        sock.sendall(b"PING|1|0\r\n")
        pong = reader.read_until(lambda line: line.startswith("PONG|1|"), 10)
        pparts = pong.split("|")
        check("PING|1|0 -> PONG|1|<epoch>",
              len(pparts) == 3 and pparts[1] == "1" and pparts[2].isdigit()
              and int(pparts[2]) > 1600000000, pong)
    except Exception as exc:
        failure = exc
        print("ИСКЛЮЧЕНИЕ: %s: %s" % (type(exc).__name__, exc))
    finally:
        if sock is not None:
            try:
                sock.close()
            except OSError:
                pass
        code = host.stop()
        check("процесс хоста завершён",
              code is not None,
              "код %s, %s" % (code, "по Ctrl+Break" if host.graceful else "принудительно"))

        if failure is not None:
            print("\nПоследние строки журнала хоста:")
            print(host.tail())

    failed = [item for item in RESULTS if not item[1]]
    print("\nИтог: %d проверок, успешно %d, неудачно %d"
          % (len(RESULTS), len(RESULTS) - len(failed), len(failed)))
    if failure is not None or failed:
        return 1
    print("ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ")
    return 0


if __name__ == "__main__":
    sys.exit(main())
