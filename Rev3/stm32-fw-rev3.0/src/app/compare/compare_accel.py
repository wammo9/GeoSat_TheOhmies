#!/usr/bin/env python3
"""Compare the EVAL-ADXL355-PMDZ (SPI) with the Rev3 accelerometer PCB (I2C).

Needs the accel_compare_log firmware on the Nucleo (it streams both sensors).

1. Record one capture per configuration (board orientation / situation):

     python compare_accel.py capture --config still   --seconds 60 --port /dev/tty.usbmodem2103
     python compare_accel.py capture --config z_up    --seconds 20 --port ...
     python compare_accel.py capture --config x_up    --seconds 20 --port ...
     python compare_accel.py capture --config tilted  --seconds 20 --port ...

   Name them anything; "still" is used for the noise spectrum (board flat and not
   moving, ideally on a concrete floor, cable slack, nobody walking nearby: whatever
   shakes the floor shows up as noise). Each capture is saved as a CSV in results/accelcompare/.

2. Draw the graphs from everything recorded so far:

     python compare_accel.py plot

   Writes to results/accelcompare/plots/ :
     noise_spectrum.png     noise density vs frequency, both boards, X/Y/Z  (the "still" capture)
     xyz_<config>.png       X, Y, Z of both boards with their difference, one figure per config
     difference_summary.png mean PCB - EVAL difference per axis for every config
     summary.csv            the numbers behind the plots

   --still NAME picks which capture is the still one. Put the two boards side by side,
   same orientation (same axes up), or the X/Y/Z differences are meaningless.

Capture also accepts --file saved_serial_output.txt instead of a port.
"""
import argparse
import csv
import re
import sys
import time
from pathlib import Path

import numpy as np

G = 9.80665
LSB_PER_G = 256000.0
ODR_HZ = 125.0
DATASHEET_UG = 22.5          # ADXL355 noise density, ug/sqrt(Hz), +/-2 g
COLORS = {"eval": "#1d4ed8", "pcb": "#c2410c", "diff": "#15803d"}
NAMES = {"eval": "EVAL (SPI)", "pcb": "PCB (I2C)"}
LINE = re.compile(r"^([EP]),(\d+),(-?\d+),(-?\d+),(-?\d+)\s*$")
AXES = "xyz"


# ---------------------------------------------------------------- capture
def parse_lines(lines):
    rows = []
    for ln in lines:
        m = LINE.match(ln.strip())
        if m:
            k, t, x, y, z = m.groups()
            rows.append(dict(sensor="eval" if k == "E" else "pcb", t_ms=int(t),
                             x=int(x), y=int(y), z=int(z)))
    return rows


def capture(a):
    if a.file:
        lines = Path(a.file).read_text().splitlines()
    else:
        import serial
        lines = []
        end = time.time() + a.seconds
        with serial.Serial(a.port, a.baud, timeout=1) as ser:
            ser.reset_input_buffer()
            print(f"Recording '{a.config}' for {a.seconds:.0f} s from {a.port} (Ctrl-C once to stop early)")
            try:
                while time.time() < end:
                    raw = ser.readline().decode("utf-8", errors="replace").strip()
                    if raw.startswith("#"):
                        print(raw)
                    lines.append(raw)
                    if len(lines) % 250 == 0:
                        print(f"  {int(end - time.time()):3d} s left, {len(lines)} lines", end="\r")
            except KeyboardInterrupt:
                pass
        print()
    rows = parse_lines(lines)
    n_e = sum(r["sensor"] == "eval" for r in rows)
    n_p = sum(r["sensor"] == "pcb" for r in rows)
    if not n_e or not n_p:
        sys.exit(f"Need data from both boards (EVAL {n_e} samples, PCB {n_p}). Check the #OK / #FAIL "
                 "lines printed above and the wiring; nothing saved.")
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    path = out / f"{a.config}_{time.strftime('%Y%m%d_%H%M%S')}.csv"
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=["sensor", "t_ms", "x", "y", "z"])
        w.writeheader()
        w.writerows(rows)
    print(f"Saved {path}  (EVAL {n_e} samples, PCB {n_p} samples)")


# ---------------------------------------------------------------- analysis
def load(path):
    """-> {'eval': (t_s, Nx3 m/s^2), 'pcb': (...)}"""
    rows = list(csv.DictReader(open(path)))
    out = {}
    for s in ("eval", "pcb"):
        r = [x for x in rows if x["sensor"] == s]
        if len(r) < 10:
            continue
        t = np.array([int(x["t_ms"]) for x in r], float) / 1000.0
        v = np.array([[int(x["x"]), int(x["y"]), int(x["z"])] for x in r], float) * (G / LSB_PER_G)
        order = np.argsort(t, kind="stable")
        out[s] = (t[order], v[order])
    return out


def rate(t):
    return (len(t) - 1) / (t[-1] - t[0])


def drop_percent(t):
    gaps = np.diff(t)
    return 100.0 * np.sum(gaps > 1.6 / ODR_HZ) / max(1, len(gaps))


def uniform(t, v, fs, t0=None, t1=None):
    """Resample onto a uniform grid (heals the +/-1 ms timestamp jitter and the odd dropped sample)."""
    t0 = t[0] if t0 is None else t0
    t1 = t[-1] if t1 is None else t1
    grid = np.arange(t0, t1, 1.0 / fs)
    return grid, np.column_stack([np.interp(grid, t, v[:, i]) for i in range(3)])


def detrend(v, fs, window_s):
    """Remove slow drift (tilt creep, temperature) with a moving average."""
    n = max(3, int(window_s * fs))
    c = np.concatenate([[0.0], np.cumsum(v)])
    idx = np.arange(len(v))
    lo = np.clip(idx - n // 2, 0, len(v))
    hi = np.clip(idx + n // 2 + 1, 0, len(v))
    return v - (c[hi] - c[lo]) / (hi - lo)


def welch(x, fs, nper):
    """One-sided power spectral density (units^2/Hz), Hann window, 50% overlap."""
    nper = min(nper, len(x))
    step = nper // 2
    w = np.hanning(nper)
    scale = fs * np.sum(w ** 2)
    segs = [x[i:i + nper] for i in range(0, len(x) - nper + 1, step)]
    p = np.mean([np.abs(np.fft.rfft((s - s.mean()) * w)) ** 2 for s in segs], axis=0) / scale
    p[1:-1] *= 2
    return np.fft.rfftfreq(nper, 1 / fs), p


def pairs(data):
    """Both boards on one common uniform time grid: t, eval Nx3, pcb Nx3."""
    (te, ve), (tp, vp) = data["eval"], data["pcb"]
    t0, t1 = max(te[0], tp[0]), min(te[-1], tp[-1])
    grid, e = uniform(te, ve, ODR_HZ, t0, t1)
    _, p = uniform(tp, vp, ODR_HZ, t0, t1)
    return grid - grid[0], e, p


def config_name(path):
    return re.sub(r"_\d{8}_\d{6}$", "", Path(path).stem)


def find_captures(paths):
    files = []
    for p in paths:
        p = Path(p)
        files += sorted(p.glob("*.csv")) if p.is_dir() else [p]
    latest = {}
    for f in files:
        if f.name == "summary.csv":
            continue
        latest[config_name(f)] = f          # sorted by name, so the newest capture of a config wins
    return latest


# ---------------------------------------------------------------- plots
def plot_spectrum(data, args, out, plt):
    fig, ax = plt.subplots(figsize=(9, 5))
    styles = {"x": "-", "y": "--", "z": ":"}
    rows = []
    for s in ("eval", "pcb"):
        if s not in data:
            continue
        t, v = data[s]
        fs = rate(t)
        tg, vg = uniform(t, v, fs)
        for i, a in enumerate(AXES):
            ug = detrend(vg[:, i], fs, args.detrend_s) / G * 1e6
            f, p = welch(ug, fs, min(args.nperseg, max(64, len(ug) // 8)))
            dens = np.sqrt(p)
            ax.loglog(f[1:], dens[1:], styles[a], lw=1.0, color=COLORS[s], label=f"{NAMES[s]} {a.upper()}")
            f_lo, f_hi = max(1.0, 2.0 / args.detrend_s), 0.8 * fs / 4     # above drift, below the ODR/4 low-pass
            band = (f >= f_lo) & (f <= f_hi)
            med = float(np.median(dens[band])) if band.any() else float("nan")
            rows.append((s, a, fs, float(ug.std()), med, f_lo, f_hi))
    ax.axhline(DATASHEET_UG, color="k", ls="--", lw=1, label=f"ADXL355 datasheet {DATASHEET_UG} ug/rtHz")
    ax.set_xlabel("frequency [Hz]")
    ax.set_ylabel("noise density [ug/sqrt(Hz)]")
    ax.set_title("Accelerometer Noise Spectrum: PCB vs EVAL, board still", color="#166534", fontweight="bold")
    ax.grid(alpha=0.3, which="both")
    ax.legend(fontsize=8, ncol=2)
    for sp in ("top", "right"):
        ax.spines[sp].set_visible(False)
    fig.tight_layout()
    fig.savefig(out / "noise_spectrum.png", dpi=150)
    plt.close(fig)
    return rows


def plot_config(name, data, out, plt):
    t, e, p = pairs(data)
    d_mg = (p - e) / G * 1000.0
    fig, axes = plt.subplots(3, 1, figsize=(10, 8), sharex=True)
    stats = []
    for i, a in enumerate(AXES):
        ax = axes[i]
        ax.plot(t, e[:, i], color=COLORS["eval"], lw=0.8, label=NAMES["eval"])
        ax.plot(t, p[:, i], color=COLORS["pcb"], lw=0.8, label=NAMES["pcb"])
        ax.set_ylabel(f"{a.upper()} [m/s$^2$]")
        ax2 = ax.twinx()
        ax2.plot(t, d_mg[:, i], color=COLORS["diff"], lw=0.7, ls="--", label="difference (PCB - EVAL)")
        ax2.set_ylabel("difference [mg]", color=COLORS["diff"])
        ax2.tick_params(axis="y", colors=COLORS["diff"])
        ax.grid(alpha=0.3)
        if i == 0:
            h1, l1 = ax.get_legend_handles_labels()
            h2, l2 = ax2.get_legend_handles_labels()
            ax.legend(h1 + h2, l1 + l2, fontsize=8, loc="upper right", ncol=3)
        stats.append(dict(config=name, axis=a, eval_mean=e[:, i].mean(), pcb_mean=p[:, i].mean(),
                          diff_mean_mg=d_mg[:, i].mean(), diff_std_mg=d_mg[:, i].std(),
                          diff_rms_mg=float(np.sqrt(np.mean(d_mg[:, i] ** 2)))))
    axes[-1].set_xlabel("time [s]")
    fig.suptitle(f"X / Y / Z of both boards and their difference: {name}")
    fig.tight_layout()
    fig.savefig(out / f"xyz_{name}.png", dpi=150)
    plt.close(fig)
    return stats


def plot_summary(stats, out, plt):
    configs = list(dict.fromkeys(s["config"] for s in stats))
    fig, ax = plt.subplots(figsize=(max(7, 2.2 * len(configs) + 3), 4.8))
    width = 0.8 / 3
    cols = {"x": "#1d4ed8", "y": "#c2410c", "z": "#15803d"}
    for k, a in enumerate(AXES):
        vals = [next(s for s in stats if s["config"] == c and s["axis"] == a) for c in configs]
        ax.bar(np.arange(len(configs)) + (k - 1) * width, [v["diff_mean_mg"] for v in vals], width,
               yerr=[v["diff_std_mg"] for v in vals], capsize=3, color=cols[a], label=a.upper())
    ax.axhline(0, color="k", lw=0.8)
    ax.set_xticks(np.arange(len(configs)))
    ax.set_xticklabels(configs)
    ax.set_ylabel("mean difference PCB - EVAL [mg]  (bars: +/- 1 std)")
    ax.set_title("Difference between the two boards by configuration")
    ax.grid(alpha=0.3, axis="y")
    ax.legend()
    fig.tight_layout()
    fig.savefig(out / "difference_summary.png", dpi=150)
    plt.close(fig)


def plot_all(a):
    import matplotlib
    if not a.show:
        matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    caps = find_captures(a.paths or ["results/accelcompare"])
    if not caps:
        sys.exit("No capture CSVs found. Record some with:  python compare_accel.py capture --config still ...")
    out = Path(a.out) if a.out else Path(next(iter(caps.values()))).parent / "plots"
    out.mkdir(parents=True, exist_ok=True)

    stats = []
    print(f"{'config':<14}{'EVAL Hz':>9}{'PCB Hz':>9}{'EVAL drop%':>12}{'PCB drop%':>11}")
    loaded = {}
    for name, path in caps.items():
        d = load(path)
        if "eval" not in d or "pcb" not in d:
            print(f"{name:<14}skipped: needs both boards in the capture")
            continue
        loaded[name] = d
        print(f"{name:<14}{rate(d['eval'][0]):9.1f}{rate(d['pcb'][0]):9.1f}"
              f"{drop_percent(d['eval'][0]):12.1f}{drop_percent(d['pcb'][0]):11.1f}")

    if a.still in loaded:
        rows = plot_spectrum(loaded[a.still], a, out, plt)
        print(f"\nNoise density from '{a.still}' (flat band, ug/sqrt(Hz); datasheet {DATASHEET_UG}):")
        for s, ax_, fs, rms, med, lo, hi in rows:
            print(f"  {NAMES[s]:<11} {ax_.upper()}  rms {rms:7.1f} ug   density {med:6.1f}   ({lo:.0f}-{hi:.0f} Hz)")
        with open(out / "noise_summary.csv", "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["sensor", "axis", "rate_hz", "rms_ug", "density_ug_rthz", "band_lo_hz", "band_hi_hz"])
            w.writerows(rows)
    else:
        print(f"\n(no capture named '{a.still}': skipping the noise spectrum. "
              "Record one with --config still, or pass --still NAME.)")

    for name, d in loaded.items():
        stats += plot_config(name, d, out, plt)
    if stats:
        plot_summary(stats, out, plt)
        with open(out / "summary.csv", "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=list(stats[0].keys()))
            w.writeheader()
            w.writerows(stats)
        print("\nMean difference PCB - EVAL (mg):")
        for s in stats:
            print(f"  {s['config']:<14}{s['axis'].upper()}  {s['diff_mean_mg']:8.2f} +/- {s['diff_std_mg']:.2f}")
    print(f"\nPlots saved in {out}/")
    if a.show:
        plt.show()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    c = sub.add_parser("capture", help="record one configuration from the board")
    c.add_argument("--config", required=True, help="name for this capture, e.g. still, z_up, x_up, tilted")
    c.add_argument("--port", help="serial port, e.g. /dev/tty.usbmodem2103")
    c.add_argument("--file", help="saved serial text instead of a port")
    c.add_argument("--seconds", type=float, default=60.0)
    c.add_argument("--baud", type=int, default=230400)
    c.add_argument("--out", default="results/accelcompare")

    pl = sub.add_parser("plot", help="draw the graphs from the recorded captures")
    pl.add_argument("paths", nargs="*", help="capture CSVs or folders (default results/accelcompare)")
    pl.add_argument("--still", default="still", help="name of the capture used for the noise spectrum")
    pl.add_argument("--out", help="folder for the plots (default <captures>/plots)")
    pl.add_argument("--detrend-s", type=float, default=5.0, help="drift slower than this is removed, s")
    pl.add_argument("--nperseg", type=int, default=512, help="samples per spectrum segment")
    pl.add_argument("--show", action="store_true", help="also open the plot windows")

    a = ap.parse_args()
    if a.cmd == "capture":
        if not a.port and not a.file:
            ap.error("capture needs --port or --file")
        capture(a)
    else:
        plot_all(a)


if __name__ == "__main__":
    main()
