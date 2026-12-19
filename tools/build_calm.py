"""Build the 'calm partial' table for the reTerminal E1002 from its own stock set.

Usage: python -I build_calm.py <epaper-lut-research>/tools STOCK.bin CALM.bin [--keep-row2 | --keep-rows12]

--keep-row2 keeps row 2 even where it is charge-neutral (see below). Use it for a range where the calm table
leaves the new colour dependent on the old one (patches of one colour that differ in shade in the calm test).
--keep-rows12 keeps row 1 (the shake) as well, for a range where --keep-row2 is not enough. The VCOM swing that
accompanies the shake in the stock table is still left out, so unchanged pixels stay untouched.

Idea (after epaper-lut-research's S3 "flashing partial, no shake"), adapted to this panel's row structure:
  stock slot = row 0 (balancing pre-pulse + level-0 dwell), row 1 (S/K shake, with VCOM swing in the LUTC),
               row 2 (short S/K pulses, the same for every colour), rows 3.. (forming track that sets the colour).
  calm slot  = row 0's pre-pulse (unchanged in level and length) + rows 3.. (unchanged), level-0 padded in front
               so every track ends on the last frame.
               Row 1 is dropped; it must be charge-neutral by itself, and it is in every table seen so far.
               Row 2 is dropped only if it is charge-neutral by itself (the 25.5 C and 15.5-20 C tables). In the
               other tables it carries part of the slot's balance (it is S-heavy), so there it is KEPT, unchanged:
               the changed pixels then get those S/K pulses, the unchanged ones still get nothing.
  The built-in tables differ per temperature range in more than timing, so every structural assumption is
  asserted, and a table that does not fit is refused.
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
pre_of = {}      # slot -> (level token, frames) of the pre-pulse
for k in COLOURS:
    rows = t.slots[k].rows
    r0, r1, r2 = rows[0], rows[1], rows[2]
    assert r0.M == 1 and r0.RA == 1, f"slot {k} row 0"
    # row 0 = one run of a single drive level (S or K) from its first frame, then only level 0
    seg0 = s6.merge_segments([(s6.norm_level(l), n) for l, n in r0.segments()])
    assert seg0 and seg0[0][0] in ("S", "K") and all(l == "" for l, _ in seg0[1:]), f"slot {k} pre-pulse"
    tokens = {p.level for p in r0.phases if p.tp and s6.norm_level(p.level)}
    assert len(tokens) == 1 and s6.norm_level(r0.phases[0].level) == seg0[0][0], f"slot {k} pre-pulse levels"
    assert seg0[0][1] <= 255, f"slot {k} pre-pulse longer than one phase can hold"
    pre_of[k] = (r0.phases[0].level, seg0[0][1])
    seg1, seg2 = r1.segments(), r2.segments()
    assert seg1 and seg2 and {s6.norm_level(l) for l, _ in seg1} <= {"", "S", "K"} and abs(recipe.q_rows([r1], V)) < 1e-9, f"slot {k} row 1 not a balanced shake"
    assert {s6.norm_level(l) for l, _ in seg2} <= {"S", "K"}, f"slot {k} row 2 has other levels than S and K"
    ref1 = ref1 or seg1; ref2 = ref2 or seg2
    assert seg1 == ref1 and seg2 == ref2, f"slot {k}: rows 1/2 differ between slots"
q_row2 = recipe.q_rows([t.slots[COLOURS[0]].rows[2]], V)
KEEP_ROW1 = "--keep-rows12" in sys.argv[4:]
KEEP_ROW2 = KEEP_ROW1 or abs(q_row2) >= 1e-9 or "--keep-row2" in sys.argv[4:]   # not neutral: part of the balance, so it stays

# --- build
tracks = {}
for k in COLOURS:
    rows = s6.live_rows(t.slots[k].rows)
    pre = s6.Row(1, 1, 0, [s6.Phase(pre_of[k][0], pre_of[k][1])] + [s6.Phase("", 0)] * 5)
    forming = rows[3:]
    tracks[k] = [pre] + ([rows[1]] if KEEP_ROW1 else []) + ([rows[2]] if KEEP_ROW2 else []) + forming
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
    want = s6.merge_segments([(s6.norm_level(pre_of[k][0]), pre_of[k][1])] +
                             [(s6.norm_level(l), n) for r in stock[(1 if KEEP_ROW1 else 2 if KEEP_ROW2 else 3):] for l, n in r.segments()])
    got = s6.segments(d, k)
    if got and got[0][0] == "":
        pad = got[0][1]; got = got[1:]
    else:
        pad = 0
    # the stock forming track may itself start with level 0: fold that into the comparison
    w = want[:]
    assert sum(n for _, n in got) + pad == L
    flat = lambda s: [l for l, n in s for _ in range(n)]
    assert flat(s6.segments(d, k))[-sum(n for _, n in w):] == flat(w), f"slot {k}: track differs from the stock rows it is made of"
    assert all(l == "" for l in flat(s6.segments(d, k))[:L - sum(n for _, n in w)]), f"slot {k}: pad not level 0"
assert out[:7] == src[:7] and len(out) == 800
assert b"\x00" * 8 not in out

open(sys.argv[3], "wb").write(out)
print(s6.describe(out, "calm"))
print("PWR", pwr, "| VDCS (header byte 5 decoded) 0x%02X" % s6.val(src[5]), "| stock rate code", s6.val(src[6]))
print("row 1 (shake):", "KEPT, without its VCOM swing" if KEEP_ROW1 else "dropped")
print("row 2:", "KEPT (its net charge is %.2f S-frames)" % q_row2 if KEEP_ROW2 else "dropped (charge-neutral)")
for pll in (stock_rate,):
    print("refresh at PLL %02X: %s s (stock %s s)" % (pll, timing.refresh_s(out, "7.3", pll), timing.refresh_s(src, "7.3", pll)))
for name, meas in (("nominal", None), ("measured-rails 14.98", (14.98, -14.98)), ("skewed 14.82/-14.69", (14.82, -14.69))):
    r = lint.lint_s6(out, "7.3", pwr, stock_rate, cdi=0xFF, codes=COLOURS, busy_timeout=60, measured=meas)
    print(name, "lint", "PASS" if r["pass"] else "FAIL", r["fail"], r["warn"])
    if meas is None:
        assert r["pass"], "lint at nominal rails must pass"
    if meas is None: print("  ", r["info"])
print("stock q_sf (source levels only):", {k: round(recipe.q_rows(s6.live_rows(t.slots[k].rows), V), 3) for k in COLOURS})
