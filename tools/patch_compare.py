# Compare camera shots of the colour-patch test pages: calm redraws against full-redraw references.
# Usage: patch_compare.py <shots dir> <lap letters...>   (shots: ref1..ref6.png, calm<lap><page>.png, optional ref6b, after6)
# The pixel positions below (CY, cx, GLARE, BARS, BEZEL) belong to one camera position: measure your own. See docs/testing.md.
import sys, os
from PIL import Image, ImageStat
D = sys.argv[1]; laps = sys.argv[2:]
NAMES = "KWYRBG"
CY = [228, 352, 478, 604, 732, 862]
def cx(r, c): return (395 - 18 * r / 5) + c * ((1555 + 5 * r / 5) - (395 - 18 * r / 5)) / 5
GLARE = {(2, 0), (3, 0), (4, 0), (2, 1), (3, 1), (4, 1), (5, 0)}
BARS = [(500, 105, 860, 150), (1000, 105, 1600, 150)]
BEZEL = (300, 985, 1600, 1040)
def load(n): return Image.open(os.path.join(D, n + ".png")).convert("RGB")
def mean(im, b): return ImageStat.Stat(im.crop(b)).mean
def patch(im, r, c): x = cx(r, c); return mean(im, (int(x - 60), CY[r] - 28, int(x + 60), CY[r] + 28))
def lum(p): return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]
def col(page, r, c): return c if r == 5 else (c + page * (r + 1)) % 6
def norm(im):
    g = lum(mean(im, BEZEL)); return lambda p: [x * 100.0 / g for x in p]      # everything as % of the bezel's brightness
def bar(im, n): return sum(lum(n(mean(im, b))) for b in BARS) / len(BARS)
refs = {k: load(f"ref{k}") for k in range(1, 7)}
print("All values are brightness in % of the white bezel in the same shot.")
print("colour levels after a full redraw (held bottom row, six references): mean, and spread between the six shots")
base = {}
for c in range(6):
    v = [lum(norm(refs[k])(patch(refs[k], 5, c))) for k in refs]; base[c] = sum(v) / 6
    print(f"   {NAMES[c]}: {base[c]:6.2f}   spread {max(v) - min(v):.2f}")
vb = [bar(refs[k], norm(refs[k])) for k in refs]; b0 = sum(vb) / 6
print(f"   header bar: {b0:6.2f}   spread {max(vb) - min(vb):.2f}")
if os.path.exists(os.path.join(D, "ref6b.png")):
    a, b = refs[6], load("ref6b")
    d = [abs(lum(norm(a)(patch(a, r, c))) - lum(norm(b)(patch(b, r, c)))) for r in range(6) for c in range(6)]
    print(f"   repeat shot of the same picture: mean |diff| {sum(d)/36:.2f}, max {max(d):.2f}")
print("\nper lap: driven patches vs their full-redraw reference (diff in the same units); held row and bar vs the references' mean")
print("lap  n_calm | " + " ".join(f"{'->'+n:>13}" for n in NAMES) + " | held K     W     Y     R     B     G  |  bar")
i = 0
for lap in laps:
    tgt = {n: [] for n in NAMES}; held = {n: [] for n in NAMES}; bars = []; worst = []
    for k in range(1, 7):
        if not os.path.exists(os.path.join(D, f"calm{lap}{k}.png")): continue
        im = load(f"calm{lap}{k}"); n1 = norm(im); ref = refs[k]; n0 = norm(ref)
        for r in range(6):
            for c in range(6):
                d = lum(n1(patch(im, r, c))) - lum(n0(patch(ref, r, c)))
                if r == 5: held[NAMES[c]].append(lum(n1(patch(im, r, c))) - base[c]); continue
                if (r, c) in GLARE: continue
                prev = col((k - 2) % 6 + 1, r, c)
                tgt[NAMES[col(k, r, c)]].append(d); worst.append((abs(d), f"{NAMES[prev]}>{NAMES[col(k, r, c)]} {d:+.2f}"))
        bars.append(bar(im, n1) - b0)
    i += 6
    f = lambda v: f"{sum(v)/len(v):+5.2f}±{max(abs(x - sum(v)/len(v)) for x in v):4.2f}" if v else "    -     "
    print(f" {lap}   {i:4d}   | " + " ".join(f"{f(tgt[n]):>13}" for n in NAMES) + " | " + " ".join(f"{sum(held[n])/max(1,len(held[n])):+5.2f}" for n in NAMES)
          + f" | {sum(bars)/max(1,len(bars)):+5.2f}   worst: " + ", ".join(w[1] for w in sorted(worst, reverse=True)[:3]))
if os.path.exists(os.path.join(D, "after6.png")):
    im = load("after6"); n1 = norm(im)
    print("\nafter the closing full redraw (page 6): held row " + " ".join(f"{NAMES[c]} {lum(n1(patch(im, 5, c))) - base[c]:+.2f}" for c in range(6)) + f" | bar {bar(im, n1) - b0:+.2f}")
