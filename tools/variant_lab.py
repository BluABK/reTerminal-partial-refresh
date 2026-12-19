"""Try waveform variants on the reTerminal E1002 without building firmware, and film them.

Needs firmware/waveform-test on the device (its API actions "prime" and "run_variant"), a webcam pointed at the
panel, ffmpeg, and: pip install aioesphomeapi numpy. Environment:
  EPDLUT_TOOLS   the tools folder of github.com/jonasniesner/epaper-lut-research
  E1002_HOST     the device's address (default reterminal.local)
  E1002_API_KEY  the device's API encryption key (base64, as in your ESPHome secrets)
  E1002_CAMERA   the DirectShow camera name (default "USB Live camera"); change the ffmpeg input for other systems
  E1002_OUT      folder for videos, tables and logs (default ./variant-out)

Use it from a small script (see docs/testing.md, "Trying variants"):
  from variant_lab import *
  b = Band("my_stock_25.5C.bin")                       # the built-in table read from your chip
  V = {"V0": b.calm("W"),                              # the calm track of the vendor's white
       "x2": balanced(b, [row(1, 1, "03", 20, "W14 K1 03")] + b.rows("W")[4:])}
  run([job("white1", b, V, ["V0", "x2"] * 3, ["V0", "x2"] * 3)])
One job = prime (the built-in refresh puts the prior colours back), then one refresh with the variant table while
ffmpeg films it. Every patch column gets one waveform; the rows are the six prior colours. Up to seven waveforms
per job. variant_measure.py turns the video into numbers.

build() refuses a track whose net charge is more than 1 S-frame from zero, and runs the lint of epdlut.
"""
import sys, os, re, time, asyncio, subprocess, json
sys.path.insert(0, os.environ["EPDLUT_TOOLS"])
from epdlut import s6, charge, lint, recipe, timing
HOST = os.environ.get("E1002_HOST", "reterminal.local")
CAMERA = os.environ.get("E1002_CAMERA", "USB Live camera")
OUT = os.environ.get("E1002_OUT", "variant-out")
COLS = "KWYRBG"; CODE = {"K": 0, "W": 1, "Y": 2, "R": 3, "B": 5, "G": 6}

FORCE_BAND = ""     # a range name from epd_calm_tables.h: run with that range's rails, VCOM and rate although the chip is in another

class Band:
    def __init__(self, stock_path):
        self.src = open(stock_path, "rb").read()
        self.t = s6.decode_table(self.src)
        self.pwr = recipe.pwr_from_header(self.src, "3F 00"); self.V = recipe.volts(self.pwr)
        self.rate = s6.val(self.src[6])
    def rows(self, col):            # live stock rows of a colour
        return s6.live_rows(self.t.slots[CODE[col]].rows)
    def calm(self, col):            # the calm track as build_calm.py makes it for T26C: pre-pulse + rows 3..
        r = self.rows(col); seg0 = s6.merge_segments([(s6.norm_level(l), n) for l, n in r[0].segments()])
        return [row(1, 1, "%s%d" % (seg0[0][0], seg0[0][1]))] + r[3:]
    def q(self, rows): return recipe.q_rows(rows, self.V)
    def build(self, tracks, check=True, tol=1.0):
        """tracks {slot int: rows}. Returns the 800-byte table. Every track must be charge-balanced within tol S-frames."""
        L = max(s6.rows_frames(r) for r in tracks.values())
        def pad(n):
            if n <= 0: return []
            ra, rem = divmod(n, 200)
            if ra == 0: return [row(1, 1, "0%d" % rem)]
            return [row(1, ra, "0200", 1 if rem else 0, ("0%d" % rem) if rem else "")]
        padded = {k: pad(L - s6.rows_frames(r)) + list(r) for k, r in tracks.items()}
        assert all(s6.rows_frames(r) == L for r in padded.values())
        out = recipe.assemble(self.src, padded, lutc=[(L, self.rate)], right_align=False)
        d = s6.decode_table(out); assert s6.encode_table(d) == out and len(out) == 800
        assert not s6.lutc_swing_bits(out) and out[:7] == self.src[:7] and d.block_frames()[4] == 0
        for k, r in tracks.items():
            q = self.q(r)
            if check: assert abs(q) <= tol, "slot %d: net charge %.2f S-frames" % (k, q)
        if check:
            res = lint.lint_s6(out, "7.3", self.pwr, self.rate, cdi=0x9F, codes=sorted(tracks), busy_timeout=60, measured=None)
            bad = [f for f in res["fail"] if not f.startswith("L6 border")]; assert not bad, bad
        self.last_s = timing.refresh_s(out, "7.3", self.rate)
        return out

def row(M, RA, a, RB=0, b=""):
    def ph(s):
        out = []
        for tok in s.split():
            m = re.fullmatch(r"(SWK|SW|SK|WK|S|W|K|0)(\d+)", tok); assert m, tok
            out.append(s6.Phase("" if m.group(1) == "0" else m.group(1), int(m.group(2))))
        assert len(out) <= 3, s
        return out + [s6.Phase("", 0)] * (3 - len(out))
    return s6.Row(M, RA, RB, ph(a) + ph(b))
def show(rows):
    return " | ".join("M%d[%dx(%s)][%dx(%s)]" % (r.M, r.RA, " ".join("%s%d" % (p.level or "0", p.tp) for p in r.phases[:3] if p.tp),
                      r.RB, " ".join("%s%d" % (p.level or "0", p.tp) for p in r.phases[3:] if p.tp)) for r in rows)
def mk_map(default=None, **over):
    """6x6 code map, rows = prior, columns = target. default: dict target letter -> slot (stock codes if None).
    over: 'KW'=7 style keyword (prior, target) -> slot."""
    d = default or CODE
    m = [[4 if r == c else d[COLS[c]] for c in range(6)] for r in range(6)]
    for k, v in over.items(): m[COLS.index(k[0])][COLS.index(k[1])] = v
    return "".join(str(x) for r in m for x in r)

def api_key():
    return os.environ["E1002_API_KEY"]

async def _run(jobs, outdir, prime=True):
    from aioesphomeapi import APIClient, LogLevel
    c = APIClient(HOST, 6053, None, noise_psk=api_key())
    await c.connect(login=True)
    ents, svcs = await c.list_entities_services()
    svc = {s.name: s for s in svcs}
    lines = []; t0 = time.time()
    def on_log(msg):
        l = re.sub(r"\x1b\[[0-9;]*m", "", msg.message.decode("utf-8", "replace")).rstrip()
        if "epdcalm" in l: lines.append(l)
    c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)
    async def call(s, data):
        r = c.execute_service(s, data)
        if asyncio.iscoroutine(r): await r
    async def wait_for(pat, timeout, start):
        t = time.time()
        while time.time() - t < timeout:
            for l in lines[start:]:
                if re.search(pat, l): return l
            await asyncio.sleep(0.3)
        return None
    results = []
    for jb in jobs:
        name, table, m0, m1 = jb[:4]; do_prime = prime and (len(jb) < 5 or jb[4])
        for attempt in range(3):
            n0 = len(lines)
            if do_prime:
                await call(svc["prime"], {})
                l = await wait_for(r"prime result|no refresh|busy, ignored", 150, n0)
                if l is None or "busy" in l: await asyncio.sleep(40); continue
                if "OK" not in l: print("PRIME:", l); break
                await asyncio.sleep(4)
            n0 = len(lines)
            vid = os.path.join(outdir, name + ".mp4")
            ff = subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "dshow", "-rtbufsize", "400M", "-video_size", "1920x1080", "-framerate", "30",
                                   "-i", "video=" + CAMERA, "-t", "100", "-c:v", "libx264", "-preset", "ultrafast", "-crf", "20", vid], stdin=subprocess.PIPE)
            await asyncio.sleep(3.0)
            await call(svc["run_variant"], {"table": table.hex(), "map_mid": m0, "map_right": m1, "cdi": 0x9F, "timeout_s": 90, "band": FORCE_BAND})
            l = await wait_for(r"variant result|no refresh|busy, ignored|bad |upload check|read-back", 110, n0)
            await asyncio.sleep(2.5)
            try: ff.communicate(b"q", timeout=20)
            except Exception: ff.kill()
            if l and "busy" in l: await asyncio.sleep(40); continue
            temp = [x for x in lines[n0:] if "chip temperature" in x]
            print(name, "->", (l or "NO RESULT").split("]: ")[-1], "|", temp[-1].split("]: ")[-1][:28] if temp else "", flush=True)
            results.append((name, l)); await asyncio.sleep(4); break
    open(os.path.join(outdir, "log_%d.txt" % int(t0)), "w").write("\n".join(lines))
    await c.disconnect()
    return results
def run(jobs, outdir=None, prime=True):
    outdir = outdir or OUT
    os.makedirs(outdir, exist_ok=True)
    for name, table, m0, m1 in [j[:4] for j in jobs]: open(os.path.join(outdir, name + ".bin"), "wb").write(table); open(os.path.join(outdir, name + ".map"), "w").write(m0 + "\n" + m1 + "\n")
    return asyncio.run(_run(jobs, outdir, prime))

def balanced(band, rest, level="K"):
    """Puts a pre-pulse of `level` (K or S) in front of `rest` so that the track's net charge is nearest zero."""
    q = band.q(rest); n = int(round(q if level == "K" else -q)); assert 0 <= n <= 500, (level, q)
    if n == 0: return rest
    return [row(1, 1, ("%s%d" % (level, n)) if n <= 250 else ("%s250 %s%d" % (level, level, n - 250)))] + rest
def job(name, band, variants, mid, right, prime=True):
    """variants: {label: rows}; mid/right: 6 labels each (the waveform used for every patch of that column)."""
    labs = list(variants); assert len(labs) <= 7
    slots = dict(zip(labs, [0, 1, 2, 3, 5, 6, 7]))
    table = band.build({slots[l]: variants[l] for l in labs})
    slots["H"] = 4
    m = lambda cols: "".join(str(slots[cols[c]]) for r in range(6) for c in range(6))
    for l in labs: print("  %-4s %4d fr q=%+.2f  %s" % (l, s6.rows_frames(variants[l]), band.q(variants[l]), show(variants[l])))
    print("  refresh %.1f s" % band.last_s)
    os.makedirs(OUT, exist_ok=True); json.dump({"mid": mid, "right": right}, open(os.path.join(OUT, name + ".json"), "w"))
    return (name, table, m(mid), m(right), prime)
