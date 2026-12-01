#!/usr/bin/env python3
"""Log power_tmp117 / power_rm3100 / power_adxl355 / power_samm10q serial output to CSV and plot current vs time.

Live from the Nucleo (close `screen` first, the port can only have one user):
    python plot_power.py --port /dev/tty.usbmodem103 --seconds 120

From a saved log (e.g. text copied out of screen):
    python plot_power.py --file mylog.txt

Output goes to results/power_<timestamp>/ : power.csv and power.png.
Ctrl-C during a live capture stops it early and still saves/plots.
"""
import argparse
import csv
import re
import sys
import time
from pathlib import Path

SENSORS = {"T": ("tmp117", "TMP117", "Temp (C)", "tab:red"),
           "B": ("rm3100", "RM3100", "|B| (uT)", "tab:green"),
           "A": ("adxl355", "ADXL355", "|a| (m/s^2)", "tab:blue"),
           "S": ("samm10q", "SAM-M10Q", "Satellites used", "tab:purple")}

LINE = re.compile(
    r"t=(?P<t>\d+) ms\s+Vbus=(?P<v>[-\d.]+) V\s+shunt=(?P<shunt>[-\d.]+) uV\s+"
    r"I=(?P<i>[-\d.]+) uA\s+P=(?P<p>[-\d.]+) uW\s+(?P<aux_name>[TBAS])=(?P<aux>[-\d.]+) (?:C|uT|ms2|sat)\s+\(n=(?P<n>\d+)\)"
)


def parse(line):
    m = LINE.search(line)
    if not m:
        return None
    d = m.groupdict()
    return dict(t_ms=int(d["t"]), vbus_v=float(d["v"]), shunt_uv=float(d["shunt"]),
                current_ua=float(d["i"]), power_uw=float(d["p"]),
                aux_name=d["aux_name"], aux=float(d["aux"]), n=int(d["n"]))


def capture(port, seconds):
    import serial
    rows = []
    end = time.time() + seconds if seconds else None
    with serial.Serial(port, 115200, timeout=1) as ser:
        ser.reset_input_buffer()
        print(f"Reading {port} ... Ctrl-C to stop")
        try:
            while end is None or time.time() < end:
                raw = ser.readline().decode("utf-8", errors="replace").strip()
                row = parse(raw)
                if row:
                    rows.append(row)
                    print(f"{row['t_ms']/1000:8.1f} s  {row['current_ua']:8.1f} uA", end="\r")
        except KeyboardInterrupt:
            pass
    print()
    return rows


def main():
    ap = argparse.ArgumentParser()
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--port", help="serial port, e.g. /dev/tty.usbmodem103")
    src.add_argument("--file", help="text file containing saved serial output")
    src.add_argument("--csv", help="power.csv from an earlier run: redraw its plot (PNG saved next to it)")
    ap.add_argument("--seconds", type=float, default=0, help="live capture length (0 = until Ctrl-C)")
    ap.add_argument("--out", default="results", help="output folder")
    ap.add_argument("--show", action="store_true", help="also open the plot window")
    a = ap.parse_args()

    if a.csv:
        with open(a.csv, newline="") as f:
            rows = [dict(t_ms=int(r["t_ms"]), vbus_v=float(r["vbus_v"]), shunt_uv=float(r["shunt_uv"]),
                         current_ua=float(r["current_ua"]), power_uw=float(r["power_uw"]),
                         aux_name=r["aux_name"], aux=float(r["aux"]), n=int(r["n"]))
                    for r in csv.DictReader(f)]
    elif a.file:
        rows = [r for r in (parse(l) for l in Path(a.file).read_text().splitlines()) if r]
    else:
        rows = capture(a.port, a.seconds)
    if not rows:
        sys.exit("No power_tmp117 / power_rm3100 / power_adxl355 / power_samm10q lines found.")

    out = Path(a.csv).parent if a.csv else Path(a.out) / time.strftime("power_" + SENSORS[rows[0]["aux_name"]][0] + "_%Y%m%d_%H%M%S")
    out.mkdir(parents=True, exist_ok=True)
    if not a.csv:
        with open(out / "power.csv", "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=rows[0].keys())
            w.writeheader()
            w.writerows(rows)

    import matplotlib
    if not a.show:
        matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    t = [(r["t_ms"] - rows[0]["t_ms"]) / 1000 for r in rows]
    cur = [r["current_ua"] for r in rows]
    mean = sum(cur) / len(cur)
    fig, (ax1, ax2) = plt.subplots(2, 1, sharex=True, figsize=(10, 6),
                                   gridspec_kw={"height_ratios": [3, 1]})
    ax1.plot(t, cur, marker=".", lw=1)
    ax1.axhline(mean, ls="--", c="gray", label=f"mean {mean:.1f} uA")
    ax1.set_ylabel("Current (uA)")
    _, label, aux_label, aux_color = SENSORS[rows[0]["aux_name"]]
    ax1.set_title(label + " supply current (INA219, 500 ms averages)")
    ax1.legend()
    ax1.grid(alpha=.3)
    ax2.plot(t, [r["aux"] for r in rows], c=aux_color)
    ax2.set_ylabel(aux_label)
    ax2.set_xlabel("Time (s)")
    ax2.grid(alpha=.3)
    fig.tight_layout()
    fig.savefig(out / "power.png", dpi=150)
    print(f"{len(rows)} points, mean {mean:.1f} uA, min {min(cur):.1f}, max {max(cur):.1f}")
    print(f"Saved {out}/power.csv and power.png")
    if a.show:
        plt.show()


if __name__ == "__main__":
    main()
