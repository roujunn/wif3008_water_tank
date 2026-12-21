"""Re-check a Part 2 Serial Monitor log independently of the sketch's own SUMMARY.

Usage:  python tools/check_part2_log.py logs/part2_normal.txt [logs/part2_stress.txt ...]

It reads the JOB / MSG / UNFINISHED rows, recomputes for each task the jobs
released, completed, maximum response time and deadline misses (late + unfinished),
and prints them next to the SUMMARY lines the board printed, so any mismatch shows.
"""
import csv
import sys
from collections import defaultdict


def check(path):
    rows, board = [], {}
    settings = ""
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if line.startswith("SETTINGS,"):
                settings = line
            elif line.startswith(("JOB,", "MSG,", "UNFINISHED,")):
                rows.append(next(csv.reader([line])))
            elif line.startswith("SUMMARY,"):
                parts = line.split(",")
                board[parts[1]] = ",".join(parts[2:])

    stats = defaultdict(lambda: {"done": 0, "late": 0, "unfin": 0, "max": 0.0, "dl": ""})
    for r in rows:
        kind, task, cmd = r[0], r[1], r[3]
        if kind == "MSG":
            if cmd != "PUMP_OFF":
                continue
            task = "PumpOff"
        s = stats[task]
        s["dl"] = r[8]
        if kind == "UNFINISHED":
            s["unfin"] += 1
            continue
        s["done"] += 1
        resp = float(r[10])
        s["max"] = max(s["max"], resp)
        if resp > float(r[8]):
            s["late"] += 1

    print(f"== {path}")
    print(f"   {settings}")
    print(f"   {'task':<10}{'released':>9}{'done':>6}{'max_resp_ms':>13}{'deadline':>9}"
          f"{'late':>6}{'unfin':>6}{'misses':>7}")
    for task in ("Sensor", "Telemetry", "Analytics", "PumpOff"):
        s = stats[task]
        rel = s["done"] + s["unfin"]
        print(f"   {task:<10}{rel:>9}{s['done']:>6}{s['max']:>13.3f}{s['dl']:>9}"
              f"{s['late']:>6}{s['unfin']:>6}{s['late'] + s['unfin']:>7}")
        if task in board:
            print(f"   {'  board:':<10}{board[task]}")
    print()


if __name__ == "__main__":
    for p in sys.argv[1:] or ["logs/part2_normal_run1"]:
        check(p)
