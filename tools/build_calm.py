"""Build the 'calm partial' table for the reTerminal E1002 from its own stock set .

Usage: python -I build_calm.py <epaper-lut-research>/tools STOCK.bin CALM.bin

Idea (after epaper-lut-research's S3 "flashing partial, no shake"), adapted to this panel's row structure:
  stock slot = row 0 (balancing pre-pulse + level-0 dwell), row 1 (8 x S10/K10 shake, with VCOM swing in the LUTC),
               row 2 (10 x S7 K2 + 10 x S2 K7), rows 3.. (forming track that sets the colour).
  calm slot  = row 0's drive phases (the pre-pulse, unchanged) + rows 3.. (unchanged), level-0 padded in front so
               every track ends on the last frame. Rows 1 and 2 are dropped; each is charge-neutral by itself.
  LUTC       = one timeline of the table length with no VCOM swing bits and the stock rate code (3) in its rate
               bits, so the frame time is the stock one whether the chip takes it from PLL or from the LUTC.
  Slots 4 and 7 stay empty = hold for unchanged pixels (as in the stock set). Colour codes stay stock:
  0 K, 1 W, 2 Y, 3 R, 5 B, 6 G. No drive level, phase time or repeat count is invented: all come from the stock set.
"""
import sys
sys.path.insert(0, sys.argv[1])
from epdlut import s6, charge, lint, recipe, timing

src = open(sys.argv[2], "rb").read()
assert len(src) == 800
t = s6.decode_table(src)
assert s6.encode_table(t) == src, "codec round trip"
COLOURS = [0, 1, 2, 3, 5, 6]
pwr = recipe.pwr_from_header(src, "3F 00")
V = recipe.volts(pwr)

# --- structure checks: refuse anything that is not the layout described above
frames = t.block_frames()
assert len({frames[k] for k in ["LUTC"] + COLOURS}) == 1, "stock blocks differ in length"
assert frames[4] == 0 and frames[7] == 0, "slots 4/7 are not empty in the stock set"
ref1 = ref2 = None
for k in COLOURS:
    rows = t.slots[k].rows
    r0, r1, r2 = rows[0], rows[1], rows[2]
    assert r0.M == 1 and r0.RA == 1, f"slot {k} row 0"
    drive = [p for p in r0.phases if p.tp and s6.norm_level(p.level)]
    assert len(drive) == 1 and drive[0] is r0.phases[0] and s6.norm_level(drive[0].level) in ("S", "K"), f"slot {k} pre-pulse"
    seg1, seg2 = r1.segments(), r2.segments()
    assert seg1 and seg2 and {s6.norm_level(l) for l, _ in seg1} <= {"", "S", "K"} and abs(recipe.q_rows([r1], V)) < 1e-9, f"slot {k} row 1 not a balanced shake"
    assert {s6.norm_level(l) for l, _ in seg2} <= {"S", "K"} and abs(recipe.q_rows([r2], V)) < 1e-9, f"slot {k} row 2 not balanced"
    ref1 = ref1 or seg1; ref2 = ref2 or seg2
    assert seg1 == ref1 and seg2 == ref2, f"slot {k}: rows 1/2 differ between slots"

# --- build
tracks = {}
for k in COLOURS:
    rows = s6.live_rows(t.slots[k].rows)
    pre = s6.Row(1, 1, 0, [s6.Phase(rows[0].phases[0].level, rows[0].phases[0].tp)] + [s6.Phase("", 0)] * 5)
    forming = rows[3:]
    tracks[k] = [pre] + forming
    q_stock = recipe.q_rows(s6.live_rows(t.slots[k].rows), V)
    q_new = recipe.q_rows(tracks[k], V)
    assert abs(q_stock - q_new) < 1e-9, f"slot {k}: charge changed {q_stock} -> {q_new}"
L_new = max(s6.rows_frames(r) for r in tracks.values())
stock_rate = s6.val(src[6])
assert {r["rate"] for r in s6.lutc_rows_raw(src) if r["M"] and (r["RA"] or r["RB"])} == {stock_rate}, "stock LUTC rate codes"
out = recipe.assemble(src, tracks, lutc=[(L_new, stock_rate)], right_align=True)

# --- verify the result against the stock set, segment by segment
d = s6.decode_table(out)
assert s6.encode_table(d) == out
L = d.refresh_frames()
assert d.block_frames()["LUTC"] == L and d.block_frames()[4] == 0 and d.block_frames()[7] == 0
assert not s6.lutc_swing_bits(out), "LUTC swings VCOM"
assert [(v, rt, n) for v, rt, n in s6.lutc_timeline(out)] == [("0", stock_rate, L)], "LUTC timeline"
for k in COLOURS:
    stock = t.slots[k].rows
    want = s6.merge_segments([(s6.norm_level(stock[0].phases[0].level), stock[0].phases[0].tp)] +
                             [(s6.norm_level(l), n) for r in stock[3:] for l, n in r.segments()])
    got = s6.segments(d, k)
    if got and got[0][0] == "":
        pad = got[0][1]; got = got[1:]
    else:
        pad = 0
    # the stock forming track may itself start with level 0: fold that into the comparison
    w = want[:]
    assert sum(n for _, n in got) + pad == L
    flat = lambda s: [l for l, n in s for _ in range(n)]
    assert flat(s6.segments(d, k))[-sum(n for _, n in w):] == flat(w), f"slot {k}: track differs from stock rows 0+3.."
    assert all(l == "" for l in flat(s6.segments(d, k))[:L - sum(n for _, n in w)]), f"slot {k}: pad not level 0"
assert out[:7] == src[:7] and len(out) == 800
assert b"\x00" * 8 not in out

open(sys.argv[3], "wb").write(out)
print(s6.describe(out, "calm"))
print("PWR", pwr, "| VDCS (header byte 5 decoded) 0x%02X" % s6.val(src[5]), "| stock rate code", s6.val(src[6]))
for pll in (3,):
    print("refresh at PLL %02X: %s s (stock %s s)" % (pll, timing.refresh_s(out, "7.3", pll), timing.refresh_s(src, "7.3", pll)))
for name, meas in (("nominal", None), ("measured-rails 14.98", (14.98, -14.98)), ("skewed 14.82/-14.69", (14.82, -14.69))):
    r = lint.lint_s6(out, "7.3", pwr, 0x03, cdi=0xFF, codes=COLOURS, busy_timeout=60, measured=meas)
    print(name, "lint", "PASS" if r["pass"] else "FAIL", r["fail"], r["warn"])
    if meas is None:
        assert r["pass"], "lint at nominal rails must pass"
    if meas is None: print("  ", r["info"])
print("stock q_sf (source levels only):", {k: round(recipe.q_rows(s6.live_rows(t.slots[k].rows), V), 3) for k in COLOURS})
