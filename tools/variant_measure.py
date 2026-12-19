"""Turn a variant_lab.py video into numbers: how much each patch flickered and where its colour ended.

Usage: python variant_measure.py VIDEO.mp4 BOXES.json REFERENCE_LABEL [chroma r,g,b]
       python variant_measure.py VIDEO.mp4 BOXES.json --matrix [--plot]
BOXES.json: {"mid": [[x,y] top-left, top-right, bottom-left, bottom-right of the 6 x 6 patch area], "right": [...]}
in camera pixels (1920 x 1080), read off a still of the test boxes. Needs ffmpeg and numpy (matplotlib for --plot).

Per patch: swings = brightness reversals of more than 10 levels (30 frames a second, so a one-frame pulse may
be missed); extra travel = brightness path beyond the net change (the best single number for "how busy it
looks"); dL, dC = end brightness and colour against the reference columns next to it in the same row. Compare
variants only inside one video, or between videos taken with the same camera settings: gain and gamma change
all of these numbers. Positions differ in light and glare, so run each comparison twice with the columns swapped.
With --matrix the video is one where the columns are the six target colours (the stock code map).
"""
import sys, os, subprocess, json, numpy as np
BOX = {}
COLS = "KWYRBG"; CX, CY, CW, CH = 700, 300, 1040, 500
def centres(q):
    (tl, tr, bl, br) = [np.array(p, float) for p in q]; out = []
    for r in range(6):
        for c in range(6):
            u, v = (c + .5) / 6, (r + .5) / 6
            out.append((1 - v) * ((1 - u) * tl + u * tr) + v * ((1 - u) * bl + u * br))
    return np.array(out)
def traces(vid):
    npy = vid[:-4] + ".npy"
    if os.path.exists(npy): return np.load(npy)
    p = subprocess.Popen(["ffmpeg", "-v", "error", "-i", vid, "-vf", f"crop={CW}:{CH}:{CX}:{CY}", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE)
    cs = {k: centres(q) - (CX, CY) for k, q in BOX.items()}; out = []; n = CW * CH * 3
    while True:
        b = p.stdout.read(n)
        if len(b) < n: break
        f = np.frombuffer(b, np.uint8).reshape(CH, CW, 3)
        out.append([[f[int(y) - 14:int(y) + 14, int(x) - 14:int(x) + 14].reshape(-1, 3).mean(0) for x, y in cs[k]] for k in ("mid", "right")])
    a = np.array(out, np.float32); np.save(npy, a); return a      # T, 2, 36, 3
def metrics(tr):               # tr: T x 3 for one patch
    s = np.convolve(tr @ [0.299, 0.587, 0.114], np.ones(3) / 3, "valid")
    a, b = tr[:45].mean(0), tr[-45:].mean(0)
    # hysteresis path: count reversals larger than TH and sum the path
    TH = 10.0; ref = s[0]; d = 0; sw = 0; path = 0.0
    for v in s[1:]:
        if v - ref > TH: sw += d != 1; d = 1; path += v - ref; ref = v
        elif ref - v > TH: sw += d != -1; d = -1; path += ref - v; ref = v
    net = abs(float(b @ [0.299, 0.587, 0.114]) - float(a @ [0.299, 0.587, 0.114]))
    ab = b - a; L2 = float(ab @ ab) + 1e-6
    tt = np.clip(((tr - a) @ ab) / L2, 0, 1); det = np.linalg.norm(tr - (a + tt[:, None] * ab), axis=1)
    det = np.convolve(det, np.ones(3) / 3, "valid")
    act = np.where(np.abs(np.diff(s)) > 1.2)[0]
    return sw, max(0.0, path - net), float(det.max()), b, (act.max() - act.min()) / 30.0 if len(act) else 0.0
def analyse(vid, quiet=False):
    a = traces(vid); res = {}
    for bi, bn in enumerate(("mid", "right")):
        M = [[metrics(a[:, bi, r * 6 + c]) for c in range(6)] for r in range(6)]
        res[bn] = M
        if quiet: continue
        print(f"== {os.path.basename(vid)} {bn}: rows = from, columns = to | swings / extra brightness travel / colour detour / end error vs unchanged patch")
        print("      " + "".join(f"{c:>18}" for c in COLS))
        for r in range(6):
            print(f"  {COLS[r]}   " + "".join("%18s" % ("-" if r == c else "%d/%3.0f/%3.0f/%3.0f" % (M[r][c][0], M[r][c][1], M[r][c][2], np.linalg.norm(M[r][c][3] - M[c][c][3]))) for c in range(6)))
    return res
def plot(vid):
    import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
    a = traces(vid); fig, ax = plt.subplots(6, 12, figsize=(26, 11), sharex=True, sharey=True)
    for bi in range(2):
        for r in range(6):
            for c in range(6):
                x = ax[r][bi * 6 + c]; tr = a[:, bi, r * 6 + c]; t = np.arange(len(tr)) / 30
                for ch, col in enumerate("rgb"): x.plot(t, tr[:, ch], col, lw=.6)
                x.plot(t, tr @ [0.299, 0.587, 0.114], "k", lw=1); x.set_title(("mid " if bi == 0 else "right ") + COLS[r] + ">" + COLS[c], fontsize=8)
    plt.tight_layout(); plt.savefig(vid[:-4] + ".png", dpi=60); plt.close()
def table2(vid, ref):
    """All patches of a column share one waveform (labels in <vid>.json). ref = label of the reference waveform."""
    import json
    lab = json.load(open(vid[:-4] + ".json")); a = traces(vid); cols = [("mid", l) for l in lab["mid"]] + [("right", l) for l in lab["right"]]
    M = [[metrics(a[:, i // 6, r * 6 + i % 6]) for i in range(12)] for r in range(6)]
    refi = [i for i, (b, l) in enumerate(cols) if l == ref]
    print(f"== {os.path.basename(vid)}: rows = prior colour; per column: swings / extra travel / end error vs '{ref}' (same row) | last row: spread of end colour over priors")
    print("     " + "".join("%15s" % (b[0] + ":" + l) for b, l in cols))
    for r in range(6):
        print(f"  {COLS[r]}  " + "".join("%15s" % ("%d/%4.0f/%3.0f" % (M[r][i][0], M[r][i][1], min(np.linalg.norm(M[r][i][3] - M[r][j][3]) for j in refi))) for i in range(12)))
    print("  sp " + "".join("%15s" % ("%.0f" % max(np.linalg.norm(M[r][i][3] - M[q][i][3]) for r in range(6) for q in range(6))) for i in range(12)))
    print("  rgb" + "".join("%15s" % ("%.0f,%.0f,%.0f" % tuple(np.mean([M[r][i][3] for r in range(6)], 0))) for i in range(12)))
def table3(vid, ref, chroma=(-0.5, -0.5, 1.0)):
    """Columns alternate reference / variant. Each variant patch is compared with the reference patches next to it
    in the same row: dL = brightness difference, dC = difference along `chroma` (default: blueness)."""
    import json
    lab = json.load(open(vid[:-4] + ".json")); a = traces(vid); cols = lab["mid"] + lab["right"]
    M = [[metrics(a[:, i // 6, r * 6 + i % 6]) for i in range(12)] for r in range(6)]
    print(f"== {os.path.basename(vid)}: rows = prior; per column: swings / extra travel / dL / dC against the '{ref}' columns next to it; 'all' = mean over priors")
    print("     " + "".join("%18s" % ("mr"[i // 6] + ":" + cols[i]) for i in range(12)))
    out = {}
    def cell(r, i):
        nb = [j for j in (i - 1, i + 1) if j // 6 == i // 6 and cols[j] == ref]
        if cols[i] == ref or not nb: return M[r][i][0], M[r][i][1], 0.0, 0.0
        d = M[r][i][3] - np.mean([M[r][j][3] for j in nb], 0)
        return M[r][i][0], M[r][i][1], float(d @ [0.299, 0.587, 0.114]), float(d @ chroma)
    for r in range(6):
        print(f"  {COLS[r]}  " + "".join("%18s" % ("%d/%4.0f/%+3.0f/%+3.0f" % cell(r, i)) for i in range(12)))
    print("  all" + "".join("%18s" % ("%d/%4.0f/%+3.0f/%+3.0f" % tuple(np.mean([cell(r, i) for r in range(6)], 0))) for i in range(12)))
    print("  refs rgb: " + "  ".join("%s %.0f,%.0f,%.0f" % ((COLS[r],) + tuple(np.mean([M[r][i][3] for i in range(12) if cols[i] == ref], 0))) for r in range(6)))

if __name__ == "__main__":
    BOX.update({k: [tuple(p) for p in q] for k, q in json.load(open(sys.argv[2])).items()})
    if "--matrix" in sys.argv:
        analyse(sys.argv[1])
        if "--plot" in sys.argv: plot(sys.argv[1])
    else:
        ch = tuple(float(x) for x in sys.argv[4].split(",")) if len(sys.argv) > 4 else (-0.5, -0.5, 1.0)
        table3(sys.argv[1], sys.argv[3], chroma=ch)
