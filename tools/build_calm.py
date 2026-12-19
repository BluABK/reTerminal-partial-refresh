"""Build the 'calm partial' table for the reTerminal E1002 from its own stock set.

Usage: python -I build_calm.py <epaper-lut-research>/tools STOCK.bin CALM.bin [--keep-row2 | --keep-rows12] [--row2-repeats A,B] [--white-row3 N] [--white-from-black=N] [--white-reset=N] [--blue-kick=F/E] [--red-no-pause] [--green-open=N] [--recipe=FILE]

--keep-row2 keeps row 2 even where it is charge-neutral (see below). Use it for a range where the calm table
leaves the new colour dependent on the old one (patches of one colour that differ in shade in the calm test).
--keep-rows12 keeps row 1 (the shake) as well, for a range where --keep-row2 is not enough. The VCOM swing that
accompanies the shake in the stock table is still left out, so unchanged pixels stay untouched.
--row2-repeats A,B keeps row 2 with fewer repeats of its two pulse groups (stock: 10 and 10 or 11). Row 2 is the
visible flicker of the changed pixels, so fewer repeats mean a calmer redraw. Only repeat counts that leave
row 2's net charge as it is in the stock table are accepted (for 10,11 that is any A, A+1).
--white-row3 N is an EXPERIMENT that changes the vendor's waveform: the white slot's first forming row (row 3,
40 repeats of a short white pulse with a black kick in the 25.5 C table; it is what makes pixels that turn white
flicker for about nine seconds) is cut to N repeats (0 drops it), and the white slot's pre-pulse is shortened by
the charge that leaves with it, so the slot stays balanced. White may come out less clean. Test before use.
--white-from-black=N puts that shortened white waveform (row 3 cut to N repeats) into slot 7, which the stock
table leaves empty, and leaves the white slot itself as the vendor made it. The driver gives code 7 to pixels
that go from black to white and code 1 to all other pixels that turn white. On our unit the short waveform gave
a clean white from black and from blue, and a yellowish one from red (2026-12-19). With slot 7 in use the
border must be moved to slot 4 (CDI 9F in place of FF); the driver and the test firmware do that.
--white-reset=N (needs --white-from-black) replaces the white slot itself: N frames of S, N frames of K, a short
pause, then the white-from-black waveform. The S and K pulses bring a pixel of any colour to black the quiet way,
and the short white then works as it does from black. Measured on our unit in the 25.5 C range with N = 47:
about 5 brightness swings where the vendor's white makes about 86, in 10 s, and the white is the same from every
starting colour (very slightly warmer than the vendor's white). This changes the vendor's waveform. Test before use.
--blue-kick=F/E changes the blue slot: the vendor's blue is a long weak pulse train with a strong K "kick" of a
few frames in every repeat, and each kick is a visible dip. With this option the kick is F frames long and, in
the main train, only every E-th repeat has one; the pre-pulse grows by the charge the kicks no longer carry.
Measured with 1/3: the same blue within what a webcam can tell, with about a sixth of the flicker. With no kicks
at all, or with weak kicks, blue came out darker and greyer. This changes the vendor's waveform. Test before use.
--red-no-pause changes the red slot: the vendor's red is a train of repeats, each a one-frame strong S kick, a
pause, and a weak pulse. The pause is where the kick shows as a dip. With this option the pause is left out of
every repeat (the kicks all stay: with fewer kicks, or weak ones, red came out duller). Measured: the same red,
about a fifth of the flicker, and the slot is 6 s shorter. This changes the vendor's waveform. Test before use.
--green-open=N changes the green slot: the vendor's green opens with repeats of a strong S pulse and a long strong
K pulse (10 in the 25.5 C table), which are most of what a pixel turning green is seen to do, and then forms the
colour with a second train. With this option the opening has N repeats and the pre-pulse is re-balanced (it can
change sign). Measured with N = 2: brightness and colour as the vendor's within what a webcam can tell, about a
third of the flicker. With N = 0 or 1 the green depended more on the colour before. This changes the vendor's
waveform. Test before use.
--recipe=FILE takes whole tracks from a JSON file, for a band whose rows do not fit the options above:
  {"K": [[M, RA, "A phases", RB, "B phases"], ...], "W": [...], ...}     colours K W Y R B G; others stay as built
One list per row, in time order; phases are written as in this tool's printout ("W11 K2", "0" for level 0, at
most three per group). The pre-pulse is not written: it is worked out so that the track's net charge is nearest
zero (S or K, whichever is needed), and a track that cannot be balanced within half an S-frame is refused.
A recipe is made by trying variants (tools/variant_lab.py). It holds rows of the vendor's waveform, so keep it
private, like the tables. This changes the vendor's waveform. Test before use.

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
ROW2_REP = None
for i, a in enumerate(sys.argv[4:]):
    if a == "--row2-repeats":
        ROW2_REP = tuple(int(x) for x in sys.argv[5 + i].split(","))
        assert len(ROW2_REP) == 2 and ROW2_REP[0] >= 1 and ROW2_REP[1] >= 1
WHITE_ROW3 = None
for i, a in enumerate(sys.argv[4:]):
    if a == "--white-row3":
        WHITE_ROW3 = int(sys.argv[5 + i]); assert WHITE_ROW3 >= 0
WHITE = 1     # the white slot's colour code
WFK = None    # --white-from-black=N
for a in sys.argv[4:]:
    if a.startswith("--white-from-black="):
        WFK = int(a.split("=", 1)[1]); assert WFK >= 0 and WHITE_ROW3 is None
WFK_SLOT = 7
WRESET = None   # --white-reset=N
BLUEK = None    # --blue-kick=F/E
BLUE = 5
for a in sys.argv[4:]:
    if a.startswith("--white-reset="):
        WRESET = int(a.split("=", 1)[1]); assert 10 <= WRESET <= 120 and WFK is not None, "--white-reset needs --white-from-black"
    if a.startswith("--blue-kick="):
        BLUEK = tuple(int(x) for x in a.split("=", 1)[1].split("/")); assert len(BLUEK) == 2 and BLUEK[0] >= 1 and BLUEK[1] >= 1
CHANGED = set()   # slots whose track is deliberately not the vendor's
RED = 3
GREEN = 6
RECIPE = None
for a in sys.argv[4:]:
    if a.startswith("--recipe="): RECIPE = a.split("=", 1)[1]
GREEN_OPEN = None
for a in sys.argv[4:]:
    if a.startswith("--green-open="):
        GREEN_OPEN = int(a.split("=", 1)[1]); assert GREEN_OPEN >= 0
RED_NOPAUSE = "--red-no-pause" in sys.argv[4:]
def row2_of(rows):
    r = rows[2]
    if ROW2_REP is None: return r
    assert r.M == 1
    n = s6.Row(1, ROW2_REP[0], ROW2_REP[1], list(r.phases))
    assert abs(recipe.q_rows([n], V) - recipe.q_rows([r], V)) < 1e-9, "these repeat counts change row 2's net charge"
    return n
KEEP_ROW2 = KEEP_ROW1 or abs(q_row2) >= 1e-9 or "--keep-row2" in sys.argv[4:] or ROW2_REP is not None   # not neutral: part of the balance, so it stays

# --- build
tracks = {}
for k in COLOURS:
    rows = s6.live_rows(t.slots[k].rows)
    pre = s6.Row(1, 1, 0, [s6.Phase(pre_of[k][0], pre_of[k][1])] + [s6.Phase("", 0)] * 5)
    forming = rows[3:]
    if k == WHITE and WHITE_ROW3 is not None:
        r3 = rows[3]
        assert r3.M == 1 and r3.RA == 1 and all(s6.norm_level(p.level) == "" for p in r3.phases[:3] if p.tp), "white row 3 layout"
        assert WHITE_ROW3 <= r3.RB and s6.norm_level(pre_of[k][0]) == "K"
        new3 = [s6.Row(1, 1, WHITE_ROW3, list(r3.phases))] if WHITE_ROW3 else []
        q_gone = recipe.q_rows([r3], V) - recipe.q_rows(new3, V)       # S-frames of white drive that leave
        n_pre = pre_of[k][1] - int(round(q_gone))                     # K frames are -1 each: shorten by as many
        assert n_pre >= 1
        pre = s6.Row(1, 1, 0, [s6.Phase(pre_of[k][0], n_pre)] + [s6.Phase("", 0)] * 5)
        forming = new3 + list(rows[4:])
        print("white slot: row 3 %d -> %d repeats, pre-pulse %d -> %d frames" % (r3.RB, WHITE_ROW3, pre_of[k][1], n_pre))
    tracks[k] = [pre] + ([rows[1]] if KEEP_ROW1 else []) + ([row2_of(rows)] if KEEP_ROW2 else []) + forming
    q_stock = recipe.q_rows(s6.live_rows(t.slots[k].rows), V)
    q_new = recipe.q_rows(tracks[k], V)
    if k == WHITE and WHITE_ROW3 is not None:
        assert abs(q_stock - q_new) <= 0.5, f"white slot: charge changed {q_stock} -> {q_new}"
        print("white slot: net charge %.2f -> %.2f S-frames" % (q_stock, q_new))
    else:
        assert abs(q_stock - q_new) < 1e-9, f"slot {k}: charge changed {q_stock} -> {q_new}"
if WFK is not None:
    rows = s6.live_rows(t.slots[WHITE].rows); r3 = rows[3]
    assert r3.M == 1 and r3.RA == 1 and all(s6.norm_level(p.level) == "" for p in r3.phases[:3] if p.tp), "white row 3 layout"
    assert WFK <= r3.RB and s6.norm_level(pre_of[WHITE][0]) == "K"
    new3 = [s6.Row(1, 1, WFK, list(r3.phases))] if WFK else []
    n_pre = pre_of[WHITE][1] - int(round(recipe.q_rows([r3], V) - recipe.q_rows(new3, V)))
    assert n_pre >= 1
    tracks[WFK_SLOT] = [s6.Row(1, 1, 0, [s6.Phase(pre_of[WHITE][0], n_pre)] + [s6.Phase("", 0)] * 5)] + new3 + list(rows[4:])
    q7, q1 = recipe.q_rows(tracks[WFK_SLOT], V), recipe.q_rows(s6.live_rows(t.slots[WHITE].rows), V)
    assert abs(q7 - q1) <= 0.5, f"white-from-black slot: charge {q7} against the white slot's {q1}"
    print("slot 7 = white from black: row 3 %d -> %d repeats, pre-pulse %d -> %d frames, net charge %.2f (white slot %.2f)"
          % (r3.RB, WFK, pre_of[WHITE][1], n_pre, q7, q1))
if WRESET is not None:
    P = s6.Phase
    tracks[WHITE] = [s6.Row(1, 1, 0, [P("S", WRESET), P("K", WRESET), P("", 10)] + [P("", 0)] * 3)] + list(tracks[WFK_SLOT])
    q1n = recipe.q_rows(tracks[WHITE], V)
    assert abs(q1n - recipe.q_rows(tracks[WFK_SLOT], V)) < 1e-9 and abs(q1n) <= 1.0
    CHANGED.add(WHITE)
    print("white slot = S%d K%d, pause, then the white-from-black waveform: %d frames, net charge %.2f" % (WRESET, WRESET, s6.rows_frames(tracks[WHITE]), q1n))
if BLUEK is not None:
    F, E = BLUEK; P = s6.Phase; nl = s6.norm_level
    rows = s6.live_rows(t.slots[BLUE].rows); main, tail_, rest = rows[3], rows[4], rows[5:]
    def kick_group(r):      # B group = weak pulse then K kick, nothing else; returns (weak level, frames, kick frames)
        b = [p for p in r.phases[3:] if p.tp]
        assert r.M == 1 and r.RA == 1 and len(b) == 2 and nl(b[0].level) not in ("", "K", "S") and nl(b[1].level) == "K", "blue row layout"
        return b[0].level, b[0].tp, b[1].tp
    lv, n, kf = kick_group(main); lv2, n2, kf2 = kick_group(tail_)
    assert F <= kf and F <= kf2 and nl(pre_of[BLUE][0]) == "K"
    kicked = lambda lvl, fr, kfr: [P(lvl, fr), P("K", F)] + ([P("", kfr - F)] if kfr > F else [])
    fill = lambda ph: ph + [P("", 0)] * (3 - len(ph))
    lead = s6.Row(1, 1, 0, list(main.phases[:3]) + [P("", 0)] * 3)
    if E == 1:
        new_main = [s6.Row(1, 1, main.RB, list(main.phases[:3]) + fill(kicked(lv, n, kf)))]
    else:
        new_main = ([lead] if lead.frames() else []) + [s6.Row(round(main.RB / E), E - 1, 1, fill([P(lv, n), P("", kf)]) + fill(kicked(lv, n, kf)))]
    new_tail = s6.Row(1, 1, tail_.RB, list(tail_.phases[:3]) + fill(kicked(lv2, n2, kf2)))
    body = new_main + [new_tail] + list(rest)
    n_pre = int(round(recipe.q_rows(body, V)))            # K frames are -1 each
    assert pre_of[BLUE][1] <= n_pre <= 500
    pre = s6.Row(1, 1, 0, ([P("K", n_pre)] if n_pre <= 250 else [P("K", 250), P("K", n_pre - 250)]) + [P("", 0)] * (5 if n_pre <= 250 else 4))
    tracks[BLUE] = [pre] + body
    assert len(tracks[BLUE]) <= 7 and abs(recipe.q_rows(tracks[BLUE], V)) <= 0.5
    CHANGED.add(BLUE)
    print("blue slot: kick %d frames in every %s repeat, pre-pulse %d -> %d frames, %d frames, net charge %.2f"
          % (F, "" if E == 1 else "%d." % E, pre_of[BLUE][1], n_pre, s6.rows_frames(tracks[BLUE]), recipe.q_rows(tracks[BLUE], V)))
if RED_NOPAUSE:
    P = s6.Phase; nl = s6.norm_level
    i = 1 + (1 if KEEP_ROW1 else 0) + (1 if KEEP_ROW2 else 0)       # index of the first forming row in the track
    r = tracks[RED][i]; bgrp = [p for p in r.phases[3:] if p.tp]
    assert r.M == 1 and r.RA == 1 and r.RB >= 2 and len(bgrp) == 3, "red row layout"
    assert nl(bgrp[0].level) == "S" and bgrp[0].tp <= 2 and nl(bgrp[1].level) == "" and nl(bgrp[2].level) not in ("", "S", "K"), "red row layout"
    new = s6.Row(1, 1, r.RB, list(r.phases[:3]) + [bgrp[0], bgrp[2], P("", 0)])
    q0 = recipe.q_rows(tracks[RED], V)
    tracks[RED] = tracks[RED][:i] + [new] + tracks[RED][i + 1:]
    assert abs(recipe.q_rows(tracks[RED], V) - q0) < 1e-9
    CHANGED.add(RED)
    print("red slot: pause of %d frames left out of each of the %d repeats, %d frames" % (bgrp[1].tp, r.RB, s6.rows_frames(tracks[RED])))
if GREEN_OPEN is not None:
    P = s6.Phase; nl = s6.norm_level
    i = 1 + (1 if KEEP_ROW1 else 0) + (1 if KEEP_ROW2 else 0)
    r = tracks[GREEN][i]; bgrp = [p for p in r.phases[3:] if p.tp]
    assert r.M == 1 and r.RA == 1 and GREEN_OPEN <= r.RB and len(bgrp) == 3, "green row layout"
    assert nl(bgrp[0].level) == "" and nl(bgrp[1].level) == "S" and nl(bgrp[2].level) == "K", "green row layout"
    body = [s6.Row(1, 1, GREEN_OPEN, list(r.phases))] + tracks[GREEN][i + 1:]
    assert not (KEEP_ROW1 or KEEP_ROW2), "--green-open is only worked out for tables where rows 1 and 2 are dropped"
    q = recipe.q_rows(body, V); n = int(round(abs(q))); lvl = "K" if q > 0 else "S"
    assert n <= 250
    tracks[GREEN] = ([s6.Row(1, 1, 0, [P(lvl, n)] + [P("", 0)] * 5)] if n else []) + body
    assert abs(recipe.q_rows(tracks[GREEN], V)) <= 0.5
    CHANGED.add(GREEN)
    print("green slot: opening %d -> %d repeats, pre-pulse %s%d -> %s%d, %d frames, net charge %.2f"
          % (r.RB, GREEN_OPEN, nl(pre_of[GREEN][0]), pre_of[GREEN][1], lvl, n, s6.rows_frames(tracks[GREEN]), recipe.q_rows(tracks[GREEN], V)))
if RECIPE is not None:
    import json, re
    P = s6.Phase
    def phs(txt):
        out = []
        for tok in txt.split():
            m = re.fullmatch(r"(SWK|SW|SK|WK|S|W|K|0)(\d+)", tok); assert m, "recipe phase '%s'" % tok
            out.append(P("" if m.group(1) == "0" else m.group(1), int(m.group(2))))
        assert len(out) <= 3, "more than three phases in a group: " + txt
        return out + [P("", 0)] * (3 - len(out))
    for letter, rws in json.load(open(RECIPE)).items():
        k = {"K": 0, "W": 1, "Y": 2, "R": 3, "B": 5, "G": 6}[letter]
        body = [s6.Row(int(M), int(RA), int(RB), phs(a) + phs(bb)) for M, RA, a, RB, bb in rws]
        q = recipe.q_rows(body, V); n = int(round(abs(q))); lvl = "K" if q > 0 else "S"
        assert n <= 500 and len(body) <= 7
        pre = [] if n == 0 else [s6.Row(1, 1, 0, ([P(lvl, n)] if n <= 250 else [P(lvl, 250), P(lvl, n - 250)]) + [P("", 0)] * (5 if n <= 250 else 4))]
        tracks[k] = pre + body
        assert abs(recipe.q_rows(tracks[k], V)) <= 0.5, "recipe track %s: net charge %.2f" % (letter, recipe.q_rows(tracks[k], V))
        CHANGED.add(k)
        print("recipe %s: pre-pulse %s%d, %d frames, net charge %.2f" % (letter, lvl, n, s6.rows_frames(tracks[k]), recipe.q_rows(tracks[k], V)))
L_new = max(s6.rows_frames(r) for r in tracks.values())
stock_rate = s6.val(src[6])
assert {r["rate"] for r in s6.lutc_rows_raw(src) if r["M"] and (r["RA"] or r["RB"])} == {stock_rate}, "stock LUTC rate codes"
out = recipe.assemble(src, tracks, lutc=[(L_new, stock_rate)], right_align=True)

# --- verify the result against the stock set, segment by segment
d = s6.decode_table(out)
assert s6.encode_table(d) == out
L = d.refresh_frames()
assert d.block_frames()["LUTC"] == L and d.block_frames()[4] == 0 and d.block_frames()[7] == (L if WFK is not None else 0)
assert not s6.lutc_swing_bits(out), "LUTC swings VCOM"
assert [(v, rt, n) for v, rt, n in s6.lutc_timeline(out)] == [("0", stock_rate, L)], "LUTC timeline"
for k in COLOURS:
    if (k == WHITE and WHITE_ROW3 is not None) or k in CHANGED:
        continue      # deliberately not the stock track; its charge was checked above and the lint checks it again
    stock = t.slots[k].rows
    want = s6.merge_segments([(s6.norm_level(pre_of[k][0]), pre_of[k][1])] +
                             [(s6.norm_level(l), n) for r in ([stock[1]] if KEEP_ROW1 else []) + ([row2_of(stock)] if KEEP_ROW2 else []) + list(stock[3:]) for l, n in r.segments()])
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
print("row 2:", ("KEPT%s (its net charge is %.2f S-frames)" % (" with repeats %d,%d" % ROW2_REP if ROW2_REP else "", q_row2)) if KEEP_ROW2 else "dropped (charge-neutral)")
for pll in (stock_rate,):
    print("refresh at PLL %02X: %s s (stock %s s)" % (pll, timing.refresh_s(out, "7.3", pll), timing.refresh_s(src, "7.3", pll)))
for name, meas in (("nominal", None), ("measured-rails 14.98", (14.98, -14.98)), ("skewed 14.82/-14.69", (14.82, -14.69))):
    r = lint.lint_s6(out, "7.3", pwr, stock_rate, cdi=0xFF, codes=COLOURS + ([WFK_SLOT] if WFK is not None else []), busy_timeout=60, measured=meas)
    print(name, "lint", "PASS" if r["pass"] else "FAIL", r["fail"], r["warn"])
    if meas is None:
        assert r["pass"], "lint at nominal rails must pass"
    if meas is None: print("  ", r["info"])
print("stock q_sf (source levels only):", {k: round(recipe.q_rows(s6.live_rows(t.slots[k].rows), V), 3) for k in COLOURS})
