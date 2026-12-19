"""Extract the 800-byte waveform table from a device log and write it as a .bin file.

Usage: python table_from_log.py LOG.txt OUT.bin [LABEL]

Understands two log formats:
  - the probe firmware (firmware/probe): lines "... A-A1-sda 0000 <64 hex digits>" (LABEL defaults to A-A1-sda).
    That dump starts with one dummy byte, which is dropped here.
  - the e1002_calm driver, when it meets a temperature band it has no table for: lines "... TABLE 000 <hex>"
    (use LABEL TABLE). That dump has no dummy byte.
If the log holds several dumps with the same label, the last complete one wins.
"""
import hashlib, re, sys

def main():
    log, out = sys.argv[1], sys.argv[2]
    label = sys.argv[3] if len(sys.argv) > 3 else "A-A1-sda"
    skip = 0 if label == "TABLE" else 1
    pat = re.compile(r"\b" + re.escape(label) + r" (\d+) ([0-9A-Fa-f]+)\s*$")
    chunks = {}
    for line in open(log, encoding="utf-8", errors="replace"):
        m = pat.search(re.sub(r"\x1b\[[0-9;]*m", "", line).rstrip())
        if m:
            chunks[int(m.group(1))] = bytes.fromhex(m.group(2))
    assert chunks, f"no '{label}' lines found in {log}"
    data = bytearray()
    for off in sorted(chunks):
        assert off == len(data), f"gap in the dump at byte {len(data)} (a log line is missing; capture the log again)"
        data += chunks[off]
    table = bytes(data[skip:skip + 800])
    assert len(table) == 800, f"only {len(table)} table bytes in the dump"
    assert table[0] == 0xFF and any(b != 0xFF for b in table[1:8]), "this does not look like a waveform table header"
    open(out, "wb").write(table)
    print(f"{out}: 800 bytes, sha1 {hashlib.sha1(table).hexdigest()}")

main()
