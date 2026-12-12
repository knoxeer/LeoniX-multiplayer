#!/usr/bin/env python3
"""Сверка синхронизации машин по журналам игроков с сервера.

    python tools/sync_report.py --fetch                 # забрать сегодняшний журнал по ssh и разобрать
    python tools/sync_report.py журнал.jsonl --minutes 10

Строки C — где машина игрока A была на самом деле, строки D — где игрок B видел её копию (см. trace_cars в
src/coop.cpp). Часы компьютеров выравниваются по времени прихода кусков на сервер минус половина пинга.
"""
import argparse
import bisect
import collections
import json
import math
import os
import re
import statistics
import subprocess
import sys
import time

SERVER = os.environ.get("LEONIX_SSH_SERVER", "")  # user@host вашего сервера
KEY = os.path.expanduser(os.environ.get("LEONIX_SSH_KEY", "~/.ssh/id_ed25519"))
HEAD = re.compile(r"^nick=.* member=\d+ session=\d+ sent=(\d+) rtt=(\d+)$")


def fetch(minutes):
    """Только чтение: последние строки сегодняшнего файла журналов."""
    day = time.strftime("%Y-%m-%d", time.gmtime())
    command = f"tail -n {max(2000, minutes * 400)} /var/lib/leonix/reports/{day}.jsonl"
    done = subprocess.run(["ssh", "-i", KEY, "-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10",
                           SERVER, command], capture_output=True, check=True)
    return done.stdout.decode("utf-8", "replace").splitlines()


def read(lines, minutes):
    entries = []
    for line in lines:
        try:
            entries.append(json.loads(line))
        except ValueError:
            pass
    if not entries:
        sys.exit("В журнале нет записей.")
    since = max(e["t"] for e in entries) - minutes * 60000
    players = collections.defaultdict(lambda: {"nick": "", "offsets": [], "C": [], "D": collections.defaultdict(list), "T": collections.defaultdict(list)})
    for e in entries:
        if e["t"] < since:
            continue
        p = players[(e["session"], e["member"])]
        p["nick"] = e["nick"]
        for text in e["text"].split("\n"):
            head = HEAD.match(text)
            if head:
                p["offsets"].append(e["t"] - int(head[2]) / 2 - int(head[1]))
                continue
            f = text.split()
            try:
                if len(f) == 12 and f[0] == "C":
                    p["C"].append((int(f[1]), *map(float, f[3:10]), int(f[10])))
                elif len(f) == 8 and f[0] == "T":  # настоящая машина тестового бота: тот же компьютер и часы
                    p["T"][int(f[2])].append((int(f[1]), *map(float, f[3:6]), 0.0, 0.0, float(f[6]), float(f[7]), 0))
                elif len(f) == 17 and f[0] == "D":
                    p["D"][int(f[2])].append((int(f[1]), *map(float, f[3:11]), int(f[11]), int(f[12]), int(f[13]), float(f[14]), float(f[15])))
            except ValueError:
                pass
    for p in players.values():
        p["offset"] = statistics.median(p["offsets"]) if p["offsets"] else 0.0
        p["C"] = sorted((row[0] + p["offset"], *row[1:]) for row in p["C"])
        for member, rows in p["T"].items():
            p["T"][member] = sorted((row[0] + p["offset"], *row[1:]) for row in rows)
        for member, rows in p["D"].items():
            p["D"][member] = sorted((row[0] + p["offset"], *row[1:]) for row in rows)
    return players


def truth(rows, times, t):
    """Где машина A была в момент t (между соседними строками C не дальше 350 мс)."""
    i = bisect.bisect_left(times, t)
    if i == 0 or i == len(rows) or times[i] - times[i - 1] > 350:
        return None
    a, b = rows[i - 1], rows[i]
    k = (t - a[0]) / max(1e-6, b[0] - a[0])
    lerp = lambda n: a[n] + (b[n] - a[n]) * k
    turn = (b[6] - a[6] + 180) % 360 - 180
    seconds = max(1e-3, (b[0] - a[0]) / 1000)
    return (lerp(1), lerp(2), lerp(3)), a[6] + turn * k, lerp(7), ((b[1] - a[1]) / seconds, (b[2] - a[2]) / seconds), a[8]


def share(values, q):
    values = sorted(values)
    return values[min(len(values) - 1, int(q * len(values)))]


def table(name, values, unit):
    if values:
        print(f"  {name:34} средняя {statistics.fmean(values):6.2f}  95% {share(values, .95):6.2f}  худшая {max(values):7.2f} {unit}")


def report(players):
    for key, b in players.items():
        for member, seen in b["D"].items():
            a = players.get((key[0], member))
            if member in b["T"]:
                a = {"nick": "тестовый бот", "C": b["T"][member]}
            title = f"{b['nick']} (участник {key[1]}) видит машину участника {member}"
            print(f"\n{title}{' — ' + a['nick'] if a else ''}: {len(seen)} замеров")
            table("копия отстаёт от своей цели", [math.dist(r[1:4], r[5:8]) for r in seen], "м")
            jumps = [math.dist(p[1:4], r[1:4]) for p, r in zip(seen, seen[1:]) if r[0] - p[0] < 250]
            table("сдвиг копии за один замер", jumps, "м")
            print(f"  кадров наугад (экстраполяция): {100 * sum(r[11] for r in seen) / len(seen):.0f}%")
            if not a or not a["C"]:
                print("  настоящих позиций нет: этот игрок не присылал строк C (бот, не за рулём или без новой сборки)")
                continue
            times = [r[0] for r in a["C"]]
            error, along, across, yaw, worst = [], [], [], [], []
            for r in seen:
                real = truth(a["C"], times, r[0])
                if not real:
                    continue
                pos, heading, speed, velocity, keys = real
                dx, dy = r[1] - pos[0], r[2] - pos[1]
                gap = math.dist(r[1:4], pos)
                error.append(gap)
                yaw.append(abs((r[4] - heading + 180) % 360 - 180))
                length = math.hypot(*velocity)
                if length > 3:
                    along.append(-(dx * velocity[0] + dy * velocity[1]) / length)
                    across.append(abs(dx * velocity[1] - dy * velocity[0]) / length)
                worst.append((gap, r[0], speed, keys, r[9], r[11]))
            if not error:
                print("  замеры A и B не совпали по времени")
                continue
            table("ошибка копии против настоящей", error, "м")
            table("из неё позади по ходу (− впереди)", along, "м")
            table("из неё вбок", across, "м")
            table("ошибка курса", yaw, "°")
            print("  худшие моменты:")
            last = 0
            shown = 0
            for gap, t, speed, keys, age, guess in sorted(worst, reverse=True):
                if abs(t - last) < 3000:
                    continue
                pressed = "".join(n for bit, n in ((1, "W"), (2, "S"), (4, "A"), (8, "D"), (16, "␣")) if keys & bit) or "-"
                print(f"    {time.strftime('%H:%M:%S', time.localtime(t / 1000))}  {gap:6.2f} м  скорость {speed:5.1f} м/с  "
                      f"клавиши {pressed:4} возраст кадра {age} мс{'  наугад' if guess else ''}")
                last, shown = t, shown + 1
                if shown == 5:
                    break
    drivers = [f"{p['nick']}: {len(p['C'])} строк C" for p in players.values() if p["C"]]
    print("\nЗа рулём: " + (", ".join(drivers) or "никто"))


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("file", nargs="?", help="скачанный файл reports/ГГГГ-ММ-ДД.jsonl")
    parser.add_argument("--fetch", action="store_true", help="взять сегодняшний журнал с сервера по ssh")
    parser.add_argument("--minutes", type=int, default=5, help="сколько последних минут разбирать")
    args = parser.parse_args()
    if args.fetch:
        lines = fetch(args.minutes)
    elif args.file:
        with open(args.file, encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
    else:
        parser.error("укажите файл или --fetch")
    report(read(lines, args.minutes))


if __name__ == "__main__":
    main()
