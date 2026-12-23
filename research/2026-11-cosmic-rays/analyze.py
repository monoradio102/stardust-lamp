#!/usr/bin/env python3
"""Analysis, Monte Carlo and figures for the paper (星屑灯 v2, firmware 2.5.2).

    python3 analyze.py <dir with HK-003_YYYYMMDD.log and HK-004_YYYYMMDD.log> [--out <dir>]

Writes results.json, data/*.csv, figures/*_{light,dark}.png (Japanese, for README.md) and
paper/figures/{ja,en}/*.png (for the PDFs). Needs numpy, scipy and matplotlib.

The logs are written by the logging PC (one line per message, its own NTP time first):
  "e,A" / "e,B" / "e,C"    every hit of tube A, tube B and every coincidence ("ev on"); host time, ~0.5 s batches
  "dt,<us>"                 HK-004 only ("dt on"): tB - tA measured on the board for every A-B pair within 5 ms
  "<s>,<hv>,...,<A>,<B>,<C>,...,<v5>,<mode>"   the board's own one-minute record
  "# baro <hPa> hPa, <C> C" the board's barometer, every 10 minutes
"""
import argparse
import collections
import csv
import datetime as dt
import glob
import json
import math
import os
import re

import numpy as np
from scipy import stats

# HK-003: the run of the paper. The lamp was laid on its back by hand (tubes side by side) and stood up again;
# one minute either side of each move is left out. The upright run is exactly 7 days (168 hours).
SIDE = ("2026-12-16T09:36:00", "2026-12-16T12:14:00")
UP = ("2026-12-16T12:16:00", "2026-12-23T12:16:00")
# HK-004 (same board and firmware, its own pair of tubes): time differences of the pairs, 24 hours.
# A 1.5 mm aluminium plate lay between its tubes in this period (another experiment); chance overlaps do not
# depend on it, only on the single rates.
DT_RUN = ("2026-12-20T14:19:15", "2026-12-21T14:19:15")
WIN_US, DT_MAX_US = 100, 5000          # coincidence window, widest pair reported with "dt on"
DEAD_US = 200                          # dead time per tube
HV_V = 380
# tubes as mounted on HK-003, measured: metal cathode 6 cm long, 10 mm across, centres 12 mm apart, one exactly
# above the other. The counting length is the cathode less a little at each end, so 5.5 cm is worked out too.
TUBE_D_CM, TUBE_SEP_CM = 1.0, 1.2
L_MAIN, L_SHORT = 6.0, 5.5
I0_REF = 70e-4                         # vertical intensity of muons, cm^-2 s^-1 sr^-1 [PDG]
P_COEF_REF = (-0.15, -0.20)            # %/hPa, muons at sea level

LINE = re.compile(r"^(\S+) (.*)$")
MIN = re.compile(r"^(\d+),([\d.]+),(\d+),(\d+),(\d+),(\d+),(\d+),([\d.]+),(\w+)$")
BARO = re.compile(r"^# baro ([\d.]+) hPa, ([-\d.]+) C$")
T = dt.datetime.fromisoformat


def load(d, name):
    ev, mins, baro, dts = [], [], {}, []
    for f in sorted(glob.glob(os.path.join(d, f"{name}_*.log"))):
        for line in open(f, errors="replace"):
            m = LINE.match(line.strip())
            if not m:
                continue
            t, rest = T(m.group(1)), m.group(2)
            if rest.startswith("e,"):
                ev.append((t, rest[2:]))
            elif rest.startswith("dt,"):
                dts.append((t, int(rest[3:])))
            elif (x := MIN.match(rest)):
                mins.append((t, float(x.group(2)), int(x.group(4)), int(x.group(5)), int(x.group(6)), float(x.group(8))))
            elif (x := BARO.match(rest)):
                baro[t.replace(second=0, microsecond=0)] = (float(x.group(1)), float(x.group(2)))
    return ev, mins, sorted(baro.items()), dts


def window(xs, a, b):
    return [x for x in xs if a <= x[0] < b]


def counts(ev):
    c = collections.Counter(k for _, k in ev)
    return {k: c.get(k, 0) for k in "ABC"}


# ---------------- geometry (Monte Carlo) ----------------
def through(p, d, yc, zc, r, L):
    """Does the line p + t d cross the finite cylinder along x centred at (0, yc, zc)?"""
    py, pz = p[:, 1] - yc, p[:, 2] - zc
    a = d[:, 1] ** 2 + d[:, 2] ** 2
    b = 2 * (py * d[:, 1] + pz * d[:, 2])
    c = py ** 2 + pz ** 2 - r * r
    disc = b * b - 4 * a * c
    ok = (disc > 0) & (a > 1e-12)
    sq = np.sqrt(np.where(ok, disc, 0))
    a2 = np.where(ok, 2 * a, 1)
    x1 = p[:, 0] + (-b - sq) / a2 * d[:, 0]
    x2 = p[:, 0] + (-b + sq) / a2 * d[:, 0]
    return ok & (np.maximum(x1, x2) > -L / 2) & (np.minimum(x1, x2) < L / 2)


def acceptance(L, tilt_deg=0.0, n=2_000_000, reps=8, seed=1):
    """G = integral of A_perp(theta, phi) cos^2(theta) dOmega [cm^2 sr], so that the rate is I0 * G.
    Lines cross the plane z = 0 with directions weighted by cos^3 (intensity cos^2 x flux through the plane).
    tilt_deg turns the pair about the tube axis: 0 = one above the other, 90 = side by side.
    Also returns the zenith angles of the accepted lines and a few lines to draw."""
    rng = np.random.default_rng(seed)
    r = TUBE_D_CM / 2
    yc = TUBE_SEP_CM / 2 * math.sin(math.radians(tilt_deg))
    zc = TUBE_SEP_CM / 2 * math.cos(math.radians(tilt_deg))
    gs, th, sample = [], [], None
    for _ in range(reps):
        cz = rng.random(n) ** 0.25
        sz = np.sqrt(1 - cz * cz)
        ph = rng.random(n) * 2 * np.pi
        d = np.stack([sz * np.cos(ph), sz * np.sin(ph), -cz], 1)
        wx, wy = L / 2 + 6, 3 * TUBE_SEP_CM + 6
        p = np.stack([(rng.random(n) * 2 - 1) * wx, (rng.random(n) * 2 - 1) * wy, np.zeros(n)], 1)
        hit = through(p, d, +yc, +zc, r, L) & through(p, d, -yc, -zc, r, L)
        gs.append(hit.mean() * 4 * wx * wy * math.pi / 2)   # integral of cos^3 over the hemisphere = pi/2
        th.append(np.degrees(np.arccos(cz[hit])))
        if sample is None:
            sample = (p[hit][:60], d[hit][:60], p[~hit][:4000], d[~hit][:4000])
    return float(np.mean(gs)), float(np.std(gs) / math.sqrt(reps)), np.concatenate(th), sample


# ---------------- statistics ----------------
def poisson_fit(x):
    """Counts per minute against a Poisson law with the same mean; tail bins merged until expected >= 5."""
    x = np.asarray(x)
    lam, n, kmax = x.mean(), len(x), x.max()
    obs = np.bincount(x, minlength=kmax + 1).astype(float)
    exp = n * stats.poisson.pmf(np.arange(kmax + 1), lam)
    exp[-1] += n * stats.poisson.sf(kmax, lam)
    o, e = list(obs), list(exp)
    while len(e) > 2 and e[-1] < 5:   # pop first: "e[-2] += e.pop()" would add into the bin before the last
        last_e, last_o = e.pop(), o.pop()
        e[-1] += last_e; o[-1] += last_o
    o, e = np.array(o), np.array(e)
    chi2 = float(((o - e) ** 2 / e).sum())
    dof = len(o) - 2
    return dict(minutes=n, mean=round(float(lam), 3), var=round(float(x.var(ddof=1)), 3),
                obs=[int(v) for v in obs], exp=[round(float(v), 1) for v in exp],
                chi2=round(chi2, 1), dof=dof, p=round(float(stats.chi2.sf(chi2, dof)), 2))


def run_summary(ev, mins, a, b):
    e = window(ev, a, b)
    n = counts(e)
    rows = window(mins, a, b)
    minutes = (b - a).total_seconds() / 60
    hv = [r[1] for r in rows]
    gaps = [(y[0] - x[0]).total_seconds() for x, y in zip(rows, rows[1:])]
    # the board's record of a minute is stamped at its end: compare the events between the first and the last record
    # with the records after the first, so that no partial minute at either edge counts
    board = {k: sum(r[2 + i] for r in rows[1:]) for i, k in enumerate("ABC")}
    host = counts(window(ev, rows[0][0], rows[-1][0]))
    return dict(start=a.isoformat(timespec="minutes"), end=b.isoformat(timespec="minutes"),
                minutes=round(minutes, 1), hours=round(minutes / 60, 2), count=n, board_count=board, host_count=host,
                rate_per_min={k: round(n[k] / minutes, 3) for k in "ABC"},
                c_rate_err=round(math.sqrt(n["C"]) / minutes, 3),
                hv=dict(min=min(hv), max=max(hv), mean=round(float(np.mean(hv)), 1), sd=round(float(np.std(hv)), 2)),
                v5=dict(min=min(r[5] for r in rows), max=max(r[5] for r in rows)),
                longest_record_gap_s=round(max(gaps), 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs")
    ap.add_argument("--out", default=os.path.dirname(os.path.abspath(__file__)))
    a = ap.parse_args()
    out = a.out
    ev, mins, baro, _ = load(a.logs, "HK-003")
    side_a, side_b = T(SIDE[0]), T(SIDE[1])
    up_a, up_b = T(UP[0]), T(UP[1])
    R = {}

    # --- the two placements
    R["side"] = run_summary(ev, mins, side_a, side_b)
    R["up"] = U = run_summary(ev, mins, up_a, up_b)
    S = R["side"]
    U["board_match_pct"] = {k: round((U["host_count"][k] / U["board_count"][k] - 1) * 100, 3) for k in "ABC"}
    U["days"] = round(U["hours"] / 24, 2)

    # --- acceptance and the intensity it gives (efficiency 1)
    geo, keep = {}, {}
    for name, L in (("main", L_MAIN), ("short", L_SHORT)):
        g_, ge, th, sample = acceptance(L)
        gs_ = acceptance(L, 90)[0]
        i0 = U["rate_per_min"]["C"] / 60 / g_
        geo[name] = dict(L_cm=L, G_cm2sr=round(g_, 2), G_err=round(ge, 3), G_side=round(gs_, 3),
                         stacked_over_side=round(g_ / gs_, 2), pred_per_min=round(I0_REF * g_ * 60, 2),
                         meas_over_pred=round(U["rate_per_min"]["C"] / (I0_REF * g_ * 60), 2),
                         I0_m2=round(i0 * 1e4, 1), I0_err_m2=round(i0 * 1e4 * U["c_rate_err"] / U["rate_per_min"]["C"], 1),
                         J1_m2_s=round(i0 * math.pi / 2 * 1e4, 0), J1_cm2_min=round(i0 * math.pi / 2 * 60, 2),
                         theta_median_deg=round(float(np.median(th)), 0))
        if name == "main":
            keep = dict(th=th, rays=sample)
    R["geometry"] = geo
    R["tube"] = dict(d_mm=TUBE_D_CM * 10, sep_mm=TUBE_SEP_CM * 10, cathode_mm=L_MAIN * 10, hv_v=HV_V,
                     window_us=WIN_US, dead_us=DEAD_US, transit_ns=round(TUBE_SEP_CM * 1e-2 / 2.998e8 * 1e9, 3))
    g0 = geo["main"]["G_cm2sr"]
    R["tilt"] = {f"{t}": round(acceptance(L_MAIN, tilt_deg=t, reps=4)[0] / g0, 3) for t in (0, 15, 30, 45, 60, 75, 90)}

    # --- placement: the coincidences fall, the singles do not
    ratio = U["rate_per_min"]["C"] / S["rate_per_min"]["C"]
    ratio_err = ratio * math.hypot(1 / math.sqrt(S["count"]["C"]), 1 / math.sqrt(U["count"]["C"]))
    g = geo["main"]["stacked_over_side"]
    x = (U["rate_per_min"]["C"] - S["rate_per_min"]["C"]) / (g - 1)     # C_up = g x + s, C_side = x + s
    s_iso = S["rate_per_min"]["C"] - x
    R["placement"] = dict(ratio=round(ratio, 1), ratio_err=round(ratio_err, 1), ratio_rel_err_pct=round(ratio_err / ratio * 100, 1), geometry_ratio=g,
                          side_over_up=round(1 / ratio, 2), side_over_up_err=round(ratio_err / ratio ** 2, 2),
                          singles_change_pct={k: round((U["rate_per_min"][k] / S["rate_per_min"][k] - 1) * 100, 1) for k in "AB"},
                          iso_per_min=round(s_iso, 2), iso_share_up_pct=round(s_iso / U["rate_per_min"]["C"] * 100))

    # --- chance coincidences: predicted from the singles of HK-003, measured from the pairs of HK-004
    ra, rb = U["rate_per_min"]["A"] / 60, U["rate_per_min"]["B"] / 60
    acc = 2 * WIN_US * 1e-6 * ra * rb * 60
    R["accidental_pred"] = dict(per_min=float(f"{acc:.2g}"), per_day=round(acc * 1440, 1),
                                share_pct=float(f"{acc / U['rate_per_min']['C'] * 100:.2g}"))
    ev4, mins4, _, dts4 = load(a.logs, "HK-004")
    d_a, d_b = T(DT_RUN[0]), T(DT_RUN[1])
    e4 = window(ev4, d_a, d_b)
    n4 = counts(e4)
    s4 = (d_b - d_a).total_seconds()
    pairs = window(dts4, d_a, d_b)
    out_p = [d for _, d in pairs if WIN_US < abs(d) <= DT_MAX_US]
    in_p = [d for _, d in pairs if abs(d) <= WIN_US]
    ra4, rb4 = n4["A"] / s4, n4["B"] / s4
    exp_out = 2 * (DT_MAX_US - WIN_US) * 1e-6 * ra4 * rb4 * s4
    k = WIN_US / (DT_MAX_US - WIN_US)
    acc_in, acc_err = len(out_p) * k, math.sqrt(len(out_p)) * k
    gaps4 = [(y[0] - x_[0]).total_seconds() for x_, y in zip(e4, e4[1:])]
    R["dt_run"] = dict(start=d_a.isoformat(timespec="seconds"), end=d_b.isoformat(timespec="seconds"),
                       hours=round(s4 / 3600, 1), count=n4, rate_per_min={x_: round(v / s4 * 60, 2) for x_, v in n4.items()},
                       c_rate_err=round(math.sqrt(n4["C"]) / s4 * 60, 3),
                       pairs_in_window=len(in_p), pairs_in_window_dt_us=sorted(set(in_p)),
                       pairs_out=len(out_p), pairs_out_expected=round(exp_out, 1),
                       pairs_out_sigma=round((len(out_p) - exp_out) / math.sqrt(exp_out), 1),
                       acc_in_window=round(acc_in, 2), acc_err=round(acc_err, 2),
                       acc_share_pct=round(acc_in / n4["C"] * 100, 3), acc_share_err_pct=round(acc_err / n4["C"] * 100, 3),
                       acc_formula=round(2 * WIN_US * 1e-6 * ra4 * rb4 * s4, 2),
                       floor_per_bin=round(2 * 100e-6 * ra4 * rb4 * s4, 2),
                       longest_gap_s=round(max(gaps4), 0))

    # --- arrival statistics (upright)
    cs = [t for t, k_ in window(ev, up_a, up_b) if k_ == "C"]
    nmin = int((up_b - up_a).total_seconds() // 60)
    per = np.zeros(nmin, int)
    for t in cs:
        per[int((t - up_a).total_seconds() // 60)] += 1
    R["per_minute"] = poisson_fit(per)
    iv = np.diff([t.timestamp() for t in cs])
    m = iv.mean()
    # the host clock stamps lines in ~0.5 s batches, so a KS test on the raw times sees the steps; compare in 5 s bins
    e = np.arange(0, 125, 5)
    o = np.append(np.histogram(iv, e)[0], (iv >= e[-1]).sum())
    ex = np.append(len(iv) * (np.exp(-e[:-1] / m) - np.exp(-e[1:] / m)), len(iv) * np.exp(-e[-1] / m))
    c2 = float(((o - ex) ** 2 / ex).sum())
    R["interval"] = dict(n=len(iv), mean_s=round(m, 1), median_s=round(float(np.median(iv)), 1),
                         exp_median_s=round(m * math.log(2), 1), max_s=round(float(iv.max())),
                         p_max=round(float(len(iv) * math.exp(-iv.max() / m)), 2),
                         chi2=round(c2, 1), dof=len(o) - 2, p=round(float(stats.chi2.sf(c2, len(o) - 2)), 2), bins=len(o))

    # --- hourly counts and the barometer
    h0 = up_a.replace(minute=0) + dt.timedelta(hours=1)
    hours = []
    while h0 + dt.timedelta(hours=len(hours) + 1) <= up_b:
        hours.append(h0 + dt.timedelta(hours=len(hours)))
    hc = {k_: np.zeros(len(hours)) for k_ in "ABC"}
    for t, k_ in window(ev, hours[0], hours[-1] + dt.timedelta(hours=1)):
        hc[k_][int((t - hours[0]).total_seconds() // 3600)] += 1
    bt = np.array([b[0].timestamp() for b in baro]); bp = np.array([b[1][0] for b in baro]); btemp = np.array([b[1][1] for b in baro])
    P = np.array([bp[(bt >= h.timestamp()) & (bt < h.timestamp() + 3600)].mean() for h in hours])
    Tm = np.array([btemp[(bt >= h.timestamp()) & (bt < h.timestamp() + 3600)].mean() for h in hours])
    C = hc["C"]
    chi2 = float(((C - C.mean()) ** 2 / C.mean()).sum())
    R["hourly_c"] = dict(hours=len(hours), first=hours[0].isoformat(timespec="minutes"),
                         mean=round(float(C.mean()), 1), min=int(C.min()), max=int(C.max()),
                         chi2=round(chi2, 1), dof=len(hours) - 1, p=round(float(stats.chi2.sf(chi2, len(hours) - 1)), 2),
                         rel_err_pct=round(100 / math.sqrt(C.mean()), 1))
    dP = P - P.mean()
    X = np.column_stack([np.ones_like(dP), dP])
    w = np.array([math.log(C.mean()), 0.0])
    for _ in range(30):                                         # Poisson regression C_h = exp(a + beta dP_h)
        mu = np.exp(X @ w)
        w = w + np.linalg.solve(X.T @ (X * mu[:, None]), X.T @ (C - mu))
    cov = np.linalg.inv(X.T @ (X * np.exp(X @ w)[:, None]))
    beta, beta_err = w[1] * 100, math.sqrt(cov[1, 1]) * 100
    mu = np.exp(X @ w)
    span = float(P.max() - P.min())
    # how many times this much data a 3 sigma result at the textbook value needs
    need = (3 * beta_err / abs(np.mean(P_COEF_REF))) ** 2
    R["pressure"] = dict(p_hour_min=round(float(P.min()), 1), p_hour_max=round(float(P.max()), 1), span_hpa=round(span, 1),
                         t_min=round(float(btemp.min()), 1), t_max=round(float(btemp.max()), 1),
                         beta_pct_per_hpa=round(beta, 2), beta_err=round(beta_err, 2),
                         beta_sigma=round(abs(beta) / beta_err, 1), r=round(float(np.corrcoef(P, C)[0, 1]), 2),
                         r_temp=round(float(np.corrcoef(Tm, C)[0, 1]), 2), r_p_temp=round(float(np.corrcoef(P, Tm)[0, 1]), 2),
                         chi2_after=round(float(((C - mu) ** 2 / mu).sum()), 1), dof_after=len(hours) - 2,
                         ref=list(P_COEF_REF), readings=len(baro),
                         swing_pct=round(abs(np.mean(P_COEF_REF)) * span, 1), data_factor_3sigma=round(need))
    pd = U["rate_per_min"]["C"] * 1440
    R["per_day"] = dict(count=int(round(pd, -1)), rel_err_pct=round(100 / math.sqrt(pd), 1))

    # --- data files
    os.makedirs(os.path.join(out, "data"), exist_ok=True)
    for f in glob.glob(os.path.join(out, "data", "*.csv")):
        os.remove(f)
    with open(os.path.join(out, "data", "coincidences.csv"), "w") as f:
        wr = csv.writer(f); wr.writerow(["unix_s"])
        for t in cs:
            wr.writerow([f"{t.timestamp():.3f}"])
    with open(os.path.join(out, "data", "hourly.csv"), "w") as f:
        wr = csv.writer(f); wr.writerow(["hour_start_jst", "A", "B", "C", "pressure_hpa", "board_temp_c"])
        for i, h in enumerate(hours):
            wr.writerow([h.isoformat(timespec="minutes"), int(hc["A"][i]), int(hc["B"][i]), int(C[i]), f"{P[i]:.2f}", f"{Tm[i]:.2f}"])
    with open(os.path.join(out, "data", "pairs_hk004.csv"), "w") as f:
        wr = csv.writer(f); wr.writerow(["host_time_jst", "dt_us"])
        for t, d in pairs:
            wr.writerow([t.isoformat(timespec="milliseconds"), d])

    json.dump(R, open(os.path.join(out, "results.json"), "w"), ensure_ascii=False, indent=1)
    raw = dict(hours=hours, hc=hc, P=P, per=per, iv=iv, baro=baro, side=(side_a, side_b), up=(up_a, up_b), ev=ev,
               w=w, pairs=pairs, ra4=ra4, rb4=rb4, s4=s4, **keep)
    for theme in ("light", "dark"):   # the web page is in Japanese
        figures(os.path.join(out, "figures"), R, raw, "ja", theme, suffix=f"_{theme}")
    for lang in ("ja", "en"):
        figures(os.path.join(out, "paper", "figures", lang), R, raw, lang, "light", suffix="", scale=1.25, shrink=0.62)
    print(json.dumps({k_: R[k_] for k_ in ("up", "side", "placement", "geometry", "dt_run", "per_minute", "interval",
                                           "hourly_c", "pressure")}, ensure_ascii=False, indent=1))


# ---------------- figures ----------------
THEMES = {
    "light": dict(surface="#fcfcfb", text="#0b0b0b", text2="#52514e", grid="#e4e3df", band="#ecebe7",
                  s1="#2a78d6", s2="#eb6834", s3="#1baf7a"),
    "dark": dict(surface="#1a1a19", text="#f0efec", text2="#c3c2b7", grid="#3a3936", band="#2a2a28",
                 s1="#3987e5", s2="#d95926", s3="#199e70"),
}
LBL = {
    "ja": dict(
        cross="(a) 断面（管の軸の方向から）", sidev="(b) 側面",
        up_hourly="立てた置き方（1 時間ごと）", side_run="横に並べた置き方", c_rate="同時計数 [回/分]", pressure_hpa="気圧 [hPa]",
        datefmt="%-m/%-d %-H時", meas_min="測った分の数", pois="ポアソン分布の見込み", k_min="1 分間の同時計数 k",
        n_min="分の数", meas_iv="測った間隔", expo="指数分布", iv_x="となりの同時計数までの時間 [s]", iv_y="数（5 s ごと、対数）",
        hourly="1 時間ごと", fit="当てはめ", fit_band="当てはめの ±1σ", ref="文献値", p_x="気圧（基板の気圧計、1 時間の平均） [hPa]",
        singles="管ひとつずつ [回/分]", tubeA="管 A", tubeB="管 B", up_run="立てた置き方（上下に重ねる）",
        win="同時の窓（|Δt| ≤ 100 µs）", outside="窓の外（偶然の重なり）", floor="偶然の見込み", per_bin="組 / 100 µs",
        dt_x="時間差 |Δt| [µs]", dt_y="組の数（100 µs ごと、対数）", zen_x="天頂角 θ [度]", zen_y="割合 [%]（2.5° ごと）",
        median="中央値", tilt_x="傾けた角度 α [度]", tilt_y="同時計数の比（0° = 1）", pred="計算（cos²θ）", meas="測った値（90°）"),
    "en": dict(
        cross="(a) Cross-section (along the tube axis)", sidev="(b) Side view",
        up_hourly="Stacked (hourly)", side_run="Side by side", c_rate="Coincidences [min$^{-1}$]", pressure_hpa="Pressure [hPa]",
        datefmt="%b %-d %H:00", meas_min="Observed minutes", pois="Poisson expectation", k_min="Coincidences in one minute, k",
        n_min="Minutes", meas_iv="Observed intervals", expo="Exponential", iv_x="Time to the next coincidence [s]",
        iv_y="Count (5 s bins, log)", hourly="Hourly", fit="Fit", fit_band="Fit ±1σ", ref="Literature value",
        p_x="Pressure (on-board barometer, hourly mean) [hPa]", singles="Single tubes [min$^{-1}$]", tubeA="Tube A", tubeB="Tube B",
        up_run="Stacked (one above the other)", win="Coincidence window (|Δt| ≤ 100 µs)", outside="Outside (chance overlaps)",
        floor="Chance expectation", per_bin="pairs / 100 µs", dt_x="Time difference |Δt| [µs]", dt_y="Pairs (100 µs bins, log)",
        zen_x="Zenith angle θ [deg]", zen_y="Fraction [%] (2.5° bins)", median="median", tilt_x="Tilt α [deg]",
        tilt_y="Coincidence ratio (0° = 1)", pred="Calculated (cos²θ)", meas="Measured (90°)"),
}


def figures(d, R, raw, lang, theme, suffix, scale=1.0, shrink=1.0):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.dates as mdates
    import matplotlib.pyplot as plt
    from matplotlib import font_manager
    from matplotlib.patches import Circle, Patch, Rectangle
    from matplotlib.ticker import FuncFormatter, LogLocator, NullLocator
    p = os.path.expanduser("~/Library/Fonts/NotoSansJP-VariableFont_wght.ttf")
    if os.path.exists(p):
        font_manager.fontManager.addfont(p)
        plt.rcParams["font.family"] = font_manager.FontProperties(fname=p).get_name()
    plt.rcParams["mathtext.fontset"] = "dejavusans"
    plt.rcParams["font.size"] = 10 * scale
    fs = lambda n: n * scale   # the paper prints figures at column width: larger letters
    os.makedirs(d, exist_ok=True)
    C_, L = THEMES[theme], LBL[lang]

    def style(ax):
        ax.set_facecolor(C_["surface"])
        for s in ("top", "right", "left"):
            ax.spines[s].set_visible(False)
        ax.spines["bottom"].set_color(C_["grid"])
        ax.tick_params(colors=C_["text2"], labelsize=fs(9), length=0)
        ax.yaxis.grid(True, color=C_["grid"], linewidth=0.8)
        ax.set_axisbelow(True)

    def new(h=3.4):
        fig, ax = plt.subplots(figsize=(8 * shrink, h * shrink))   # shrink: column-width figures in the paper
        fig.subplots_adjust(left=0.1, right=0.97, top=0.95, bottom=0.16)
        style(ax)
        return fig, ax

    def labels(ax, x, y):
        ax.set_xlabel(x, color=C_["text2"], fontsize=fs(9))
        ax.set_ylabel(y, color=C_["text2"], fontsize=fs(9))

    def legend(ax, **kw):
        lg = ax.legend(frameon=False, fontsize=fs(9), **kw)
        for t in lg.get_texts():
            t.set_color(C_["text"])

    def plain_log(ax):
        ax.yaxis.set_major_locator(LogLocator(base=10))
        ax.yaxis.set_minor_locator(NullLocator())
        ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,.0f}" if v >= 1 else f"{v:g}"))

    def save(fig, f):
        fig.patch.set_facecolor(C_["surface"])
        fig.savefig(os.path.join(d, f"{f}{suffix}.png"), dpi=200, facecolor=C_["surface"],
                    bbox_inches="tight", pad_inches=0.08)
        plt.close(fig)

    # detector: lines that pass both tubes (blue) and others (grey)
    ph, dh, pm, dm = raw["rays"]
    fig, axs = plt.subplots(1, 2, figsize=(8, 3.6), gridspec_kw=dict(width_ratios=[1, 1.7], wspace=0.08))
    fig.subplots_adjust(left=0.02, right=0.98, top=0.98, bottom=0.07)
    r = TUBE_D_CM / 2
    for ax, (i, lab) in zip(axs, ((1, L["cross"]), (0, L["sidev"]))):
        ax.set_facecolor(C_["surface"]); ax.set_aspect("equal"); ax.axis("off")
        ax.text(0.5, -0.02, lab, transform=ax.transAxes, ha="center", va="top", color=C_["text2"], fontsize=fs(9))
        for Pp, Dd, col, lw, al in ((pm[:25], dm[:25], C_["text2"], 0.8, 0.35), (ph, dh, C_["s1"], 1.1, 0.8)):
            for p0, d0 in zip(Pp, Dd):
                tt = np.array([-3.2, 3.2]) / max(abs(d0[2]), 0.05)
                ax.plot(p0[i] + tt * d0[i], p0[2] + tt * d0[2], color=col, linewidth=lw, alpha=al)
        for s in (+1, -1):
            zc = s * TUBE_SEP_CM / 2
            if i == 1:
                ax.add_patch(Circle((0, zc), r, facecolor=C_["band"], edgecolor=C_["text"], linewidth=1.4, zorder=5))
            else:
                ax.add_patch(Rectangle((-L_MAIN / 2, zc - r), L_MAIN, 2 * r, facecolor=C_["band"], edgecolor=C_["text"],
                                       linewidth=1.4, zorder=5))
        wd = 2.2 if i == 1 else L_MAIN / 2 + 1.2
        ax.set_xlim(-wd, wd); ax.set_ylim(-2.2, 2.2)
    save(fig, "detector")

    # timeline: hourly coincidences over the pressure, two panels
    hours, hc, Pr = raw["hours"], raw["hc"], raw["P"]
    side_a, side_b = raw["side"]
    fig, (a1, a2) = plt.subplots(2, 1, figsize=(8, 5.2), sharex=True, gridspec_kw=dict(height_ratios=[3, 2], hspace=0.12))
    fig.subplots_adjust(left=0.1, right=0.97, top=0.97, bottom=0.1)
    for ax in (a1, a2):
        style(ax)
    mid = [h + dt.timedelta(minutes=30) for h in hours]
    a1.errorbar(mid, hc["C"] / 60, yerr=np.sqrt(hc["C"]) / 60, fmt="o", markersize=2.8, color=C_["s1"], ecolor=C_["s1"],
                elinewidth=0.7, capsize=0, label=L["up_hourly"])
    S = R["side"]
    a1.errorbar([side_a + (side_b - side_a) / 2], [S["rate_per_min"]["C"]], yerr=[S["c_rate_err"]],
                xerr=[(side_b - side_a) / 2], fmt="o", markersize=4, color=C_["s2"], ecolor=C_["s2"], elinewidth=1,
                capsize=0, label=L["side_run"])
    a1.axhline(R["up"]["rate_per_min"]["C"], color=C_["text2"], linewidth=0.8, linestyle="--")
    a1.set_ylim(0, None)
    labels(a1, "", L["c_rate"])
    legend(a1, loc="lower right", ncol=2)
    a2.plot([b[0] for b in raw["baro"]], [b[1][0] for b in raw["baro"]], color=C_["s3"], linewidth=1.6)
    labels(a2, "", L["pressure_hpa"])
    a2.xaxis.set_major_formatter(mdates.DateFormatter(L["datefmt"]))
    a2.xaxis.set_major_locator(mdates.HourLocator(byhour=[0]))
    save(fig, "timeline")

    # counts per minute against Poisson
    pm_ = R["per_minute"]
    fig, ax = new()
    k = np.arange(len(pm_["obs"]))
    ax.bar(k, pm_["obs"], width=0.7, color=C_["s1"], linewidth=0, label=L["meas_min"])
    ax.plot(k, pm_["exp"], linestyle="none", marker="o", markersize=7, color=C_["text"],
            markeredgecolor=C_["surface"], markeredgewidth=2, label=L["pois"])
    for i in k:
        ax.text(i, max(pm_["obs"][i], pm_["exp"][i]) + max(pm_["obs"]) * 0.03, f"{pm_['obs'][i]:,}", ha="center",
                va="bottom", color=C_["text2"], fontsize=fs(8))
    ax.set_xticks(k); ax.set_ylim(0, max(pm_["obs"]) * 1.15)
    labels(ax, L["k_min"], L["n_min"])
    legend(ax)
    save(fig, "poisson")

    # intervals
    iv = raw["iv"]
    fig, ax = new()
    edges = np.arange(0, 250 + 5, 5)
    cnt, _ = np.histogram(iv, edges)
    ax.bar(edges[:-1] + 2.5, cnt, width=4.3, color=C_["s1"], linewidth=0, label=L["meas_iv"])
    m = iv.mean(); xs = np.linspace(0, 250, 300)
    ax.plot(xs, len(iv) * 5 / m * np.exp(-xs / m), color=C_["text"], linewidth=1.6, label=L["expo"])
    ax.set_yscale("log"); ax.set_ylim(0.5, cnt.max() * 2); plain_log(ax)
    labels(ax, L["iv_x"], L["iv_y"])
    legend(ax)
    save(fig, "intervals")

    # pressure
    C = hc["C"]; w = raw["w"]
    fig, ax = new(3.6)
    ax.errorbar(Pr, C / 60, yerr=np.sqrt(C) / 60, fmt="o", markersize=3, color=C_["s1"], ecolor=C_["s1"],
                elinewidth=0.6, capsize=0, alpha=0.85, label=L["hourly"])
    xs = np.linspace(Pr.min() - 0.5, Pr.max() + 0.5, 50)
    pr = R["pressure"]; be = pr["beta_err"] / 100
    ax.fill_between(xs, np.exp(w[0] + (w[1] - be) * (xs - Pr.mean())) / 60, np.exp(w[0] + (w[1] + be) * (xs - Pr.mean())) / 60,
                    color=C_["band"], linewidth=0, label=L["fit_band"])
    ax.plot(xs, np.exp(w[0] + w[1] * (xs - Pr.mean())) / 60, color=C_["text"], linewidth=1.6,
            label=f"{L['fit']} {pr['beta_pct_per_hpa']:+.2f} ± {pr['beta_err']:.2f} %/hPa")
    mref = np.mean(P_COEF_REF) / 100
    ax.plot(xs, C.mean() / 60 * np.exp(mref * (xs - Pr.mean())), color=C_["s2"], linewidth=1.2, linestyle="--",
            label=f"{L['ref']} {np.mean(P_COEF_REF):+.2f} %/hPa")
    labels(ax, L["p_x"], L["c_rate"])
    lo, hi = ax.get_ylim()
    ax.set_ylim(lo - (hi - lo) * 0.45, hi)   # room for the legend under the points
    legend(ax, loc="lower center", ncol=2)
    save(fig, "pressure")

    # placement
    U = R["up"]
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(8 * shrink, 3.2 * shrink), gridspec_kw=dict(width_ratios=[2, 1], wspace=0.28))
    fig.subplots_adjust(left=0.08, right=0.98, top=1 - 0.07 * scale / shrink, bottom=0.1 + 0.1 * scale / shrink)
    wbar = 0.36
    for ax, keys, ttl in ((a1, "AB", L["singles"]), (a2, "C", L["c_rate"])):
        style(ax)
        xs = np.arange(len(keys))
        top = max(U["rate_per_min"][k_] for k_ in keys)
        for off, run, col in ((-wbar / 2 - 0.01, S, C_["s2"]), (wbar / 2 + 0.01, U, C_["s1"])):
            v = [run["rate_per_min"][k_] for k_ in keys]
            ax.bar(xs + off, v, width=wbar, color=col, linewidth=0)
            for i, y in enumerate(v):
                ax.text(xs[i] + off, y + top * 0.02, f"{y:.2f}", ha="center", va="bottom", color=C_["text2"], fontsize=fs(8))
        ax.set_xticks(xs); ax.set_xticklabels([{"A": L["tubeA"], "B": L["tubeB"], "C": "C"}[k_] for k_ in keys], color=C_["text"])
        ax.set_title(ttl, color=C_["text2"], fontsize=fs(9), loc="left")
        ax.set_ylim(0, top * 1.12)
    lg = fig.legend(handles=[Patch(color=C_["s2"], label=L["side_run"]), Patch(color=C_["s1"], label=L["up_run"])],
                    loc="lower center", ncol=2, frameon=False, fontsize=fs(9))
    for t in lg.get_texts():
        t.set_color(C_["text"])
    save(fig, "placement")

    # chance overlaps: |dt| of the HK-004 pairs, 0..5 ms
    dd = np.abs([x for _, x in raw["pairs"]])
    edges = np.arange(0, DT_MAX_US + 1, 100)
    cnt, _ = np.histogram(dd, edges)
    floor = R["dt_run"]["floor_per_bin"]
    fig, ax = new()
    ax.bar(edges[:1] + 50, cnt[:1], width=86, color=C_["s1"], linewidth=0, label=L["win"])
    ax.bar(edges[1:-1] + 50, cnt[1:], width=86, color=C_["s2"], linewidth=0, label=L["outside"])
    ax.axhline(floor, color=C_["text"], linewidth=1.4, linestyle="--", label=f"{L['floor']} {floor:.2f} {L['per_bin']}")
    ax.set_yscale("log"); ax.set_ylim(0.3, cnt[0] * 3); plain_log(ax)
    labels(ax, L["dt_x"], L["dt_y"])
    legend(ax, loc="upper right")
    save(fig, "accidental")

    # zenith angle of the accepted muons
    th = raw["th"]
    fig, ax = new()
    e = np.arange(0, 91, 2.5)
    c, _ = np.histogram(th, e)
    ax.bar(e[:-1] + 1.25, c / c.sum() * 100, width=2.1, color=C_["s1"], linewidth=0)
    med = float(np.median(th))
    ax.axvline(med, color=C_["text"], linewidth=1.2, linestyle="--")
    ax.text(med + 1, ax.get_ylim()[1] * 0.92, f"{L['median']} {med:.0f}°", color=C_["text"], fontsize=fs(9))
    ax.set_xlim(0, 90)
    labels(ax, L["zen_x"], L["zen_y"])
    save(fig, "zenith")

    # tilting the pair: calculation and the measured side-by-side point
    tl = R["tilt"]
    ang = [int(k_) for k_ in tl]
    fig, ax = new(3.2)
    ax.plot(ang, [tl[str(a_)] for a_ in ang], color=C_["s1"], linewidth=2, marker="o", markersize=6, label=L["pred"])
    for a_ in ang:   # the last label goes under its point: the measured point sits just above it
        ax.text(a_, tl[str(a_)] + (0.05 if a_ < 90 else -0.09), f"{tl[str(a_)]:.2f}", ha="center", color=C_["text2"], fontsize=fs(8))
    pl = R["placement"]
    ax.errorbar([90], [pl["side_over_up"]], yerr=[pl["side_over_up_err"]], fmt="s", markersize=6, color=C_["s2"],
                ecolor=C_["s2"], capsize=0, label=L["meas"])
    ax.set_xticks(ang); ax.set_ylim(0, 1.15)
    labels(ax, L["tilt_x"], L["tilt_y"])
    legend(ax, loc="upper right")
    save(fig, "tilt")


if __name__ == "__main__":
    main()
