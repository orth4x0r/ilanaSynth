"""Version 7: the noise between the partials in 13 half-octave bands
(table.FINE_BANDS) as well as the 6 octave-wide ones, measured from the same
per-note files the table was built from (the steady noise: build_modal_piano's
median-bin measure, every table time while the key is down; the burst starts
in the shape of the noise at the first time, correct.py moves it from there).
    add_fine.py TABLE_IN TABLE_OUT --hold H [--highpass HZ] DIR [DIR2]"""
import argparse, glob, os, re, sys
import numpy as np, soundfile as sf
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE); sys.path.insert(0, os.path.join(HERE, ".."))
import table as T
import build_modal_guitar as bg
import build_modal_piano as mp

ap = argparse.ArgumentParser()
ap.add_argument("tin"); ap.add_argument("tout"); ap.add_argument("dirs", nargs="+")
ap.add_argument("--hold", type=float, required=True)
ap.add_argument("--highpass", type=float, default=60.0)
a = ap.parse_args()
t = T.load(a.tin)
assert t["version"] == 6, "version 6 tables only"
times = t["times"]
NF = len(T.FINE_BANDS)


def fine_levels(seg, rate, f0, partials, modes):
    size = 16384
    freqs = np.fft.rfftfreq(size, 1 / rate)
    keep = np.ones(len(freqs), bool)
    for f in partials:
        keep &= np.abs(freqs - f) > max(6.0, 0.2 * f0)
    for f in modes:
        keep &= np.abs(freqs - f) > 6.0
    out = np.full((NF, len(times)), np.nan)
    for ti, when in enumerate(times):
        if int(when * rate) + size // 2 > len(seg):
            continue
        mag = mp.spectrum(seg, max(0, int(when * rate) - size // 2), size)
        for k, (lo, hi) in enumerate(T.FINE_BANDS):
            sel = keep & (freqs >= max(lo, 20)) & (freqs < hi)
            if sel.sum() >= 8:
                out[k, ti] = 20 * np.log10(np.median(mag[sel]) + 1e-9)
    return out


got = {}
for d in a.dirs:
    for path in sorted(glob.glob(os.path.join(d, "*.wav"))):
        m = re.match(r".*_(\d+)_v(\d+)\.wav$", path)
        note, vel = int(m.group(1)), int(m.group(2))
        e = next((e for e in t["entries"] if e["note"] == note and e["vel"] == vel), None)
        if e is None:
            continue
        x, rate = sf.read(path, always_2d=True)
        x = bg.highpass(x, rate, a.highpass)
        if np.abs(x).max() < 1e-3:
            continue
        seg = x[:int((a.hold - 0.015) * rate)]
        seg = seg[mp.onset(seg, rate):]
        nominal = 440.0 * 2 ** ((note - 69) / 12)
        got.setdefault((note, vel), []).append(fine_levels(seg, rate, nominal * e["ratios"][0], e["ratios"] * nominal, e["modes"]))
    print("read", d, flush=True)

t["version"] = 7
for e in t["entries"]:
    parent = e["nlevels"][T.FINE_PARENT]           # [NF x times]
    meas = got.get((e["note"], e["vel"]))
    if meas:
        with np.errstate(all="ignore"):
            f = np.nanmean(np.array(meas), 0)
        # as an offset from the parent band, carried on past the last measured time
        off = f - parent
        for k in range(NF):
            ok = np.isfinite(off[k])
            if not ok.any():
                off[k] = 0.0
                continue
            last = np.where(ok)[0][-1]
            off[k, ~ok] = np.interp(np.where(~ok)[0], np.where(ok)[0], off[k, ok]) if ok.sum() > 1 else off[k, ok][0]
            off[k, last + 1:] = off[k, last]
        fine = parent + np.clip(off, -40, 40)
    else:
        fine = parent.copy()
    e["fine"] = fine
    e["fburst"] = e["burst"][T.FINE_PARENT] + (fine[:, 0] - parent[:, 0])
T.save(t, a.tout)
print("wrote", a.tout, "v7")
