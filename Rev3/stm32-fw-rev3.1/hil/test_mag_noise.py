#!/usr/bin/env python3
"""Magnetometer noise floor: RM3100 vs LIS3MDL, board perfectly still.

Answers "can it see a 10-30 nT change at 10 Hz?". Both sensors log at the same
time for --seconds while nothing moves. For each sensor and axis:
 * raw noise: rms scatter of every new sample about a slow trend (nT)
 * 10 Hz noise: samples averaged into 100 ms bins first, then the same rms.
   That's what a 10 Hz loop sees if it averages every conversion in each
   100 ms window; a loop that reads ONE conversion per cycle sees the raw noise.
 * smallest detectable step = 3 x the noise, for both cases
 * Allan deviation: noise of the mean over tau, for tau from 0.1 s up to a
   third of the capture. It falls as 1/sqrt(tau) while averaging still helps
   and flattens or rises once drift (sensor, temperature, environment) takes
   over; the minimum is the best a long average can do.
 * detection range: the averaging times over which the RM3100 can detect a
   --delta-nt change between two consecutive averages at 3 sigma, i.e. Allan
   deviation <= delta / (3 x sqrt 2). Shaded on the Allan plot.
 * optional --mean-nt: also check the flight firmware's 1-minute mean
   (Allan deviation at 60 s) and mark 1 min on the plot.

    python test_mag_noise.py                    # 30 s, pass if RM3100 can see 30 nT steps
    python test_mag_noise.py --seconds 60 --delta-nt 10
    python test_mag_noise.py --seconds 600 --delta-nt 30   # 10 min: 30 nT detection range
    python test_mag_noise.py --seconds 3600 --mean-nt 3     # 1 h, plus a 1-minute mean check
    python test_mag_noise.py --from-csv results/magnoise_.../magnoise_raw.csv
    python test_mag_noise.py --from-csv results/magnoise_.../magnoise_raw.csv --end 375
        # analyze only 0-375 s (skip a disturbance); results go in a window_* subfolder

The 1-minute figure needs at least 3 min of data; 30-60 min shows where
averaging stops helping. For long runs: same quiet spot, and expect building
HVAC, elevators and traffic to show up at the long taus.

Setup matters more than usual: nanotesla-level fields move when people walk by,
elevators run, or a laptop's fan/charger is nearby. Put the board on a
non-metal surface, a metre or more from the laptop (long USB cable), and don't
touch the bench. Anything left in the environment shows up as noise, so the
result is an upper bound on the sensor's own noise.
"""
import os
from pathlib import Path

import numpy as np

from common import (BOARD, Report, banner, base_parser, col, countdown, make_results_dir,
                    open_device, plt_setup, read_csv, save_fig, wait_for_enter, write_csv)

SENSORS = {"rm3100": ("RMG", "RM3100"), "lis3mdl": ("MAG", "LIS3MDL")}
AXES = "xyz"
BIN_S = 0.1   # 10 Hz, the flight firmware's magnetometer rate
MEAN_S = 60.0  # the flight firmware's 1-minute mean
REPORT_TAUS = (1.0, 10.0, 60.0, 600.0)


def acquire(args, out):
    if args.port == "sim":
        os.environ["HIL_SIM_MAG"] = "still"   # tell the simulator the board isn't moving
    dev = open_device(args)
    sensors = [s for s, (kind, _) in SENSORS.items() if dev.has(kind)]
    if not sensors:
        raise SystemExit("No magnetometer detected by the firmware.")
    print(f"Logging: {', '.join(SENSORS[s][1] for s in sensors)}")
    if wait_for_enter("Board on a non-metal surface, laptop a metre away, nobody touching the bench. "
                      f"Capture is {args.seconds:.0f} s.") == "q":
        dev.close()
        return []
    countdown(args.settle, "Step back")
    data = dev.stream({SENSORS[s][0]: args.period for s in sensors}, args.seconds)
    dev.close()
    rows = []
    for s in sensors:
        for r in data[SENSORS[s][0]]:
            r["sensor"] = s
            rows.append(r)
    if rows:
        write_csv(out / "magnoise_raw.csv", rows, ["sensor", "host_t", "t_ms", "mx", "my", "mz", "fresh"])
    return rows


def new_samples(rows):
    """RM3100 rows carry 'fresh'; keep only new conversions so repeats don't hide noise."""
    if rows and "fresh" in rows[0] and np.isfinite(rows[0]["fresh"]):
        fresh = [r for r in rows if r["fresh"] == 1]
        if len(fresh) > 20:
            return fresh
    return rows


def detrend(t, v, window_s):
    """Remove slow drift with a moving average over window_s (keeps the fast noise).
    t must be sorted. Cumulative sums keep this fast on hour-long captures."""
    c = np.concatenate([[0.0], np.cumsum(v)])
    lo = np.searchsorted(t, t - window_s / 2)
    hi = np.searchsorted(t, t + window_s / 2, side="right")
    return v - (c[hi] - c[lo]) / (hi - lo)


def even_bins(t, v, width):
    """Average into fixed-width bins; fill the odd empty bin (serial hiccup) by interpolation
    so Allan deviation gets an evenly spaced series. Returns values, fraction filled."""
    idx = np.floor((t - t.min()) / width).astype(int)
    counts = np.bincount(idx)
    sums = np.bincount(idx, weights=v)
    centers = np.arange(len(counts)) + 0.5
    keep = counts > 0
    return np.interp(centers, centers[keep], sums[keep] / counts[keep]), float((~keep).mean())


def allan(y, tau0, points=40):
    """Overlapping Allan deviation of evenly spaced y (spacing tau0), tau up to len/3."""
    n = len(y)
    c = np.concatenate([[0.0], np.cumsum(y)])
    taus, devs = [], []
    for m in np.unique(np.logspace(0, np.log10(max(1, n // 3)), points).astype(int)):
        avg = (c[m:] - c[:-m]) / m          # every m-sample mean
        d = avg[m:] - avg[:-m]              # adjacent, non-overlapping pairs of means
        if len(d) < 2:
            break
        taus.append(m * tau0)
        devs.append(float(np.sqrt(0.5 * np.mean(d ** 2))))
    return np.array(taus), np.array(devs)


def detection_range(axes_adev, thr):
    """Averaging-time range (lo, hi) where EVERY axis is at or below thr: the contiguous
    run around the best point. None if no averaging time gets all axes there."""
    if not axes_adev or any(len(axes_adev[a][0]) < 2 for a in AXES):
        return None
    taus = axes_adev["x"][0]
    worst = np.max([axes_adev[a][1] for a in AXES], axis=0)   # same tau grid for every axis
    ok = worst <= thr
    if not ok.any():
        return None
    i = int(np.argmin(worst))
    lo = hi = i
    while lo > 0 and ok[lo - 1]:
        lo -= 1
    while hi < len(ok) - 1 and ok[hi + 1]:
        hi += 1
    return float(taus[lo]), float(taus[hi])


def at_tau(taus, devs, tau):
    """Allan deviation at tau (log-interpolated); nan if the capture is too short."""
    if len(taus) < 2 or tau < taus[0] or tau > taus[-1]:
        return float("nan")
    return float(np.exp(np.interp(np.log(tau), np.log(taus), np.log(devs))))


def bin_average(t, v, width):
    idx = np.floor((t - t.min()) / width).astype(int)
    counts = np.bincount(idx)
    sums = np.bincount(idx, weights=v)
    keep = counts > 0
    return (np.nonzero(keep)[0] + 0.5) * width + t.min(), sums[keep] / counts[keep]


def analyze(rows, args, out, show):
    rep = Report(f"{BOARD} magnetometer noise floor")
    names = list(dict.fromkeys(r["sensor"] for r in rows))
    summary, series, adevs = [], {}, {}
    rep.note(f"Board still for the whole capture; drift slower than {args.detrend_s:.0f} s removed.\n")
    rep.note(f"{'sensor':<9}{'axis':<6}{'rate Hz':>8}{'raw nT':>9}{'10 Hz nT':>10}"
             f"{'step, 1 read':>14}{'step, 10 Hz avg':>17}")
    for n in names:
        sel = new_samples([r for r in rows if r["sensor"] == n])
        tf = col(sel, "t_ms") / 1000.0
        # firmware time is steadier than host time over long runs; fall back if it's missing
        t = tf if np.isfinite(tf).all() and np.ptp(tf) > 0 else col(sel, "host_t")
        order = np.argsort(t, kind="stable")
        t = t[order] - t[order][0]
        keep = (t >= args.start) & (t <= (args.end if args.end is not None else np.inf))
        order, t = order[keep], t[keep]
        if len(t) < 30:
            rep.check(f"{SENSORS[n][1]}: data", False, f"only {len(t)} samples")
            continue
        rate = (len(t) - 1) / (t.max() - t.min())
        series[n], adevs[n] = {}, {}
        worst_step = 0.0
        for a in AXES:
            v = col(sel, f"m{a}")[order] * 1000.0   # uT -> nT
            raw = detrend(t, v, args.detrend_s)
            tb, vb = bin_average(t, v, BIN_S)
            b10 = detrend(tb, vb, args.detrend_s)
            even, gaps = even_bins(t, v, BIN_S)     # Allan uses the raw field: no detrend
            taus, devs = allan(even, BIN_S)
            adevs[n][a] = (taus, devs)
            s = dict(sensor=n, axis=a, rate_hz=rate, raw_noise_nt=float(raw.std()),
                     noise_10hz_nt=float(b10.std()), step_3sigma_nt=float(3 * b10.std()),
                     step_1read_nt=float(3 * raw.std()),
                     mean_ut=float(v.mean() / 1000), bins_filled=gaps)
            for tau in REPORT_TAUS:
                s[f"adev_{tau:g}s_nt"] = at_tau(taus, devs, tau)
            i = int(np.argmin(devs)) if len(devs) else None
            s["adev_min_nt"] = float(devs[i]) if i is not None else float("nan")
            s["adev_min_tau_s"] = float(taus[i]) if i is not None else float("nan")
            summary.append(s)
            series[n][a] = (t, raw, tb, b10)
            worst_step = max(worst_step, s["step_3sigma_nt"])
            rep.note(f"{SENSORS[n][1]:<9}{a:<6}{rate:8.1f}{s['raw_noise_nt']:9.1f}{s['noise_10hz_nt']:10.1f}"
                     f"{s['step_1read_nt']:14.1f}{s['step_3sigma_nt']:17.1f}")
        if n == "rm3100":
            # informational: the pass/fail is the detection range from the Allan deviation below,
            # since the flight firmware averages beyond a single 10 Hz sample
            rep.note(f"    RM3100 single 10 Hz sample: worst-axis 3-sigma step {worst_step:.1f} nT "
                     f"({'meets' if worst_step <= args.delta_nt else 'needs more averaging for'} "
                     f"the {args.delta_nt:.0f} nT spec)")
            one = max(x["step_1read_nt"] for x in summary if x["sensor"] == n)
            rep.note(f"    RM3100 reading one conversion per 100 ms instead: worst-axis step {one:.1f} nT "
                     f"({'meets' if one <= args.delta_nt else 'misses'} the {args.delta_nt:.0f} nT target)")
        else:
            rep.note(f"    {SENSORS[n][1]} worst-axis 3-sigma step: {worst_step:.1f} nT (reference only)")
    by = {(s["sensor"], s["axis"]): s for s in summary}
    if all(("rm3100", a) in by and ("lis3mdl", a) in by for a in AXES):
        ratio = np.mean([by[("lis3mdl", a)]["noise_10hz_nt"] / by[("rm3100", a)]["noise_10hz_nt"]
                         for a in AXES])
        rep.note(f"\nAt 10 Hz the RM3100 is {ratio:.1f}x quieter than the LIS3MDL (mean over axes).")
    rep.note("RM3100 datasheet: ~15 nT noise at cycle count 200 (75 LSB/uT, 13 nT per count). "
             "LIS3MDL: ~320 nT rms in ultra-high-performance mode.")

    # ---- Allan deviation: how far averaging gets you ----
    span = max((series[n]["x"][0].max() for n in series), default=0.0)
    rep.note(f"\nAllan deviation (noise of the mean over tau, nT; capture {span / 60:.1f} min, "
             f"tau up to ~{span / 3:.0f} s):")
    rep.note(f"{'sensor':<9}{'axis':<6}" + "".join(f"{f'{tau:g} s':>9}" for tau in REPORT_TAUS)
             + f"{'best':>9}{'at tau':>9}")
    fmt = lambda x: f"{x:9.2f}" if np.isfinite(x) else f"{'-':>9}"
    for s in summary:
        rep.note(f"{SENSORS[s['sensor']][1]:<9}{s['axis']:<6}"
                 + "".join(fmt(s[f'adev_{tau:g}s_nt']) for tau in REPORT_TAUS)
                 + fmt(s["adev_min_nt"]) + f"{s['adev_min_tau_s']:8.0f}s")
    rm = [s for s in summary if s["sensor"] == "rm3100"]
    detect = None
    if rm:
        thr = args.delta_nt / (3 * np.sqrt(2))
        detect = detection_range(adevs.get("rm3100", {}), thr)
        if detect:
            rep.check(f"RM3100 detects a {args.delta_nt:g} nT change",  True,
                      f"all axes at or below {thr:.1f} nT for averaging times {detect[0]:.2g}-{detect[1]:.2g} s "
                      f"(3 sigma between consecutive averages)")
        else:
            rep.check(f"RM3100 detects a {args.delta_nt:g} nT change", False,
                      f"no averaging time where every axis is at or below {thr:.1f} nT")
        worst = max(rm, key=lambda s: s["adev_60s_nt"] if np.isfinite(s["adev_60s_nt"]) else -1)
        if np.isfinite(worst["adev_60s_nt"]):
            if args.mean_nt is not None:
                white = worst["noise_10hz_nt"] / np.sqrt(MEAN_S / BIN_S)
                rep.check("RM3100 1-minute mean noise", worst["adev_60s_nt"] <= args.mean_nt,
                          f"worst axis ({worst['axis'].upper()}) {worst['adev_60s_nt']:.2f} nT "
                          f"(target {args.mean_nt:g} nT; pure white noise would give {white:.2f} nT)")
            else:
                rep.note(f"    1-minute mean: worst axis ({worst['axis'].upper()}) {worst['adev_60s_nt']:.1f} nT "
                         "(no target set; add --mean-nt to check it)")
            best_tau = min(s["adev_min_tau_s"] for s in rm)
            if best_tau < span / 3 * 0.9:
                rep.note(f"    Averaging stops helping at ~{best_tau:.1f} s on at least one axis: "
                         "drift dominates beyond that.")
            else:
                rep.note("    Still improving at the longest tau: a longer capture would show where it flattens.")
        elif args.mean_nt is not None:
            rep.note(f"    RM3100 1-minute mean: capture too short (need >= {3 * MEAN_S / 60:.0f} min; "
                     "30-60 min recommended).")
        if max(s["bins_filled"] for s in rm) > 0.02:
            rep.note(f"    {max(s['bins_filled'] for s in rm):.0%} of 100 ms bins were empty and "
                     "interpolated (serial drops?): treat the short taus with care.")
    write_csv(out / "magnoise_summary.csv", summary)
    allan_rows = [dict(sensor=n, axis=a, tau_s=float(tau), adev_nt=float(d))
                  for n in adevs for a in AXES for tau, d in zip(*adevs[n][a])]
    if allan_rows:
        write_csv(out / "magnoise_allan.csv", allan_rows)

    plt = plt_setup(show)
    names_plot = list(series)
    colors = {"rm3100": "#1d4ed8", "lis3mdl": "#c2410c"}
    # One y-limit for every panel: the largest excursion of any sensor on any axis
    lim = 1.05 * max(np.abs(series[n][a][1]).max() for n in names_plot for a in AXES)
    for same, fname in ((True, "magnoise_timeseries.png"), (False, "magnoise_timeseries_own.png")):
        fig, axes = plt.subplots(3, len(names_plot), figsize=(6.5 * len(names_plot), 8), sharex=True,
                                 squeeze=False)
        for j, n in enumerate(names_plot):
            for k, a in enumerate(AXES):
                ax = axes[k, j]
                t, raw, tb, b10 = series[n][a]
                ax.plot(t, raw, lw=0.5, alpha=0.35, color=colors[n],
                        label=f"every sample ({raw.std():.0f} nT rms)")
                ax.plot(tb, b10, lw=1.2, color=colors[n], label=f"10 Hz average ({b10.std():.0f} nT rms)")
                ax.axhspan(-args.delta_nt / 2, args.delta_nt / 2, color="k", alpha=0.08,
                           label=f"{args.delta_nt:.0f} nT target" if k == 0 else None)
                if same:
                    ax.set_ylim(-lim, lim)
                ax.set(ylabel=f"{a.upper()} - trend [nT]")
                ax.legend(fontsize=7, loc="upper right")
            axes[0, j].set_title(f"{SENSORS[n][1]} ({'same scale' if same else 'own scale'})")
            axes[-1, j].set_xlabel("time [s]")
        fig.suptitle("Magnetometer noise, board still" +
                     (": both sensors on the same scale" if same else ""))
        save_fig(fig, out / fname)

    fig, ax = plt.subplots(figsize=(7.5, 4))
    xs = np.arange(3)
    w = 0.38
    for i, n in enumerate(series):
        vals = [by[(n, a)]["step_3sigma_nt"] for a in AXES]
        ax.bar(xs + (i - (len(series) - 1) / 2) * w, vals, w, color=colors[n], label=SENSORS[n][1])
    ax.axhline(args.delta_nt, color="k", ls="--", lw=1, label=f"target step {args.delta_nt:.0f} nT")
    ax.set_xticks(xs, [a.upper() for a in AXES])
    ax.set(ylabel="smallest detectable step at 10 Hz [nT]", yscale="log",
           title="3-sigma step per axis (lower is better)")
    ax.legend(fontsize=8)
    save_fig(fig, out / "magnoise_steps.png")

    if any(len(adevs[n][a][0]) > 1 for n in adevs for a in AXES):
        fig, ax = plt.subplots(figsize=(8, 5))
        styles = {"x": "-", "y": "--", "z": ":"}
        for n in adevs:
            for a in AXES:
                taus, devs = adevs[n][a]
                if len(taus) > 1:
                    ax.loglog(taus, devs, styles[a], lw=1.3, color=colors[n],
                              label=f"{SENSORS[n][1]} {a.upper()}")
            # white-noise reference from the first point of the worst axis: slope -1/2
            t0 = adevs[n]["x"][0]
            if len(t0) > 1:
                d0 = max(adevs[n][a][1][0] for a in AXES)
                ax.loglog(t0, d0 * np.sqrt(t0[0] / t0), color=colors[n], lw=0.8, alpha=0.4,
                          label=f"{SENSORS[n][1]} if pure white noise")
        thr = args.delta_nt / (3 * np.sqrt(2))
        ax.axhline(thr, color="k", ls="--", lw=1,
                   label=f"max noise to detect a {args.delta_nt:g} nT change ({thr:.1f} nT)")
        if detect:
            ax.axvspan(detect[0], detect[1], color="#16a34a", alpha=0.12, lw=0,
                       label=f"{args.delta_nt:g} nT change detectable: {detect[0]:.2g}-{detect[1]:.2g} s")
        if args.mean_nt is not None:
            ax.axvline(MEAN_S, color="k", lw=0.8, alpha=0.5)
            ax.axhline(args.mean_nt, color="k", ls=":", lw=1, label=f"1-min mean target {args.mean_nt:g} nT")
            ax.text(MEAN_S, ax.get_ylim()[1], " 1 min", va="top", fontsize=8)
        ax.set(xlabel="averaging time [s]", ylabel="noise of the average (Allan deviation) [nT]",
               title="Magnetometer noise vs averaging time (lower is better)")
        ax.grid(True, which="both", alpha=0.25)
        ax.legend(fontsize=7, ncol=2)
        save_fig(fig, out / "magnoise_allan.png")
    if show:
        plt.show()
    rep.save(out)


def main():
    p = base_parser(__doc__)
    p.add_argument("--seconds", type=float, default=30.0, help="still capture length")
    p.add_argument("--settle", type=float, default=3.0, help="countdown after Enter so you can step back")
    p.add_argument("--period", type=int, default=20, help="poll period ms")
    p.add_argument("--delta-nt", type=float, default=30.0,
                   help="smallest field change the RM3100 must detect, nT (the spec)")
    p.add_argument("--mean-nt", type=float, default=None,
                   help="optional: 1-minute mean noise target (Allan deviation at 60 s), nT")
    p.add_argument("--detrend-s", type=float, default=5.0, help="drift slower than this is removed, s")
    p.add_argument("--from-csv", help="re-analyze an existing magnoise_raw.csv")
    p.add_argument("--start", type=float, default=0.0, help="analyze from this many s into the capture")
    p.add_argument("--end", type=float, default=None, help="analyze up to this many s into the capture")
    args = p.parse_args()

    banner("MAGNETOMETER NOISE FLOOR (RM3100 vs LIS3MDL)")
    if args.from_csv:
        rows, out = read_csv(Path(args.from_csv)), Path(args.from_csv).parent
        if args.start > 0 or args.end is not None:   # keep the full-run plots; window goes alongside
            out = out / f"window_{args.start:g}-{'end' if args.end is None else f'{args.end:g}'}s"
            out.mkdir(exist_ok=True)
    else:
        out = make_results_dir("magnoise", args.out)
        rows = acquire(args, out)
    if not rows:
        print("No data captured.")
        return
    analyze(rows, args, out, not args.no_show)
    print(f"\nResults in {out}")


if __name__ == "__main__":
    main()
