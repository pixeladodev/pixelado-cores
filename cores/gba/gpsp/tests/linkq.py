#!/usr/bin/env python3
# pixelado-core-gpsp --link-query on a real binary (tests/in-container.sh): the answer for every gba_over.h entry with
# FLAGS_SERIAL, read from the gpSP source at test time (its mode from the entry's flags; GBA Player, no serial bits, is
# none), the Pokemon codes, the Pokemon family rule for a code the table does not list, codes the table does not know,
# and bad codes. Checks the header, one LINK line per code in order, LINK_END, the exit status and that nothing else
# is printed. Prints ok/FAIL lines; exit 1 on a failure.
#   linkq.py BINARY GBA_OVER_H CORE_NAME
import re
import subprocess
import sys

BIN, OVER, CORE = sys.argv[1], sys.argv[2], sys.argv[3]
SRC_DIR = OVER.rsplit("/", 1)[0] if "/" in OVER else "."
fail = 0


def check(name, ok):
    global fail
    print(("ok   " if ok else "FAIL ") + name)
    if not ok:
        fail = 1


# the FLAGS_* values, as gba_memory.c defines them
defs = {m.group(1): int(m.group(2), 0) for m in
        re.finditer(r"#define (FLAGS_\w+)\s+(0x[0-9A-Fa-f]+|\d+)", open(SRC_DIR + "/gba_memory.c").read())}
MODE_BITS = {defs["FLAGS_RFU"]: "rfu", defs["FLAGS_SERIAL_POKE"]: "mul_poke",
             defs["FLAGS_SERIAL_AW1"]: "mul_aw1", defs["FLAGS_SERIAL_AW2"]: "mul_aw2"}
SERIAL = defs["FLAGS_SERIAL"]
SERIAL_MASK = defs["FLAGS_SERIAL_MASK"]

# gba_over.h: each entry is a gamepak_code line, then its flags expression
entries = re.findall(r'"([^"\n]{4})",[^\n]*\n\s*([^\n,]+?)\s*,', open(OVER).read())
first = {}
for code, flags in entries:
    first.setdefault(code, flags)   # gpSP reads the first entry of a code, and a non-serial one ends the search


def flags_value(expr):
    value = 0
    for tok in expr.split("|"):
        tok = tok.strip()
        if tok.startswith("FLAGS_"):
            value |= defs[tok]
        else:
            value |= int(tok, 0)
    return value


CABLE = {  # retro/src/link_gba.c's real-time cable list: prefix -> consoles (only when gpSP has no mode above)
    "A7K": 4, "AZL": 4, "AMK": 4, "AFZ": 4, "ASO": 4, "A2N": 4, "B3S": 4, "BSB": 4, "AKR": 4, "AYZ": 4,
    "AE7": 4, "BE8": 4, "A88": 4, "AHU": 4, "AU2": 4,
    "AZU": 2, "AXR": 2, "AFX": 2, "AGS": 2, "AGF": 2, "BDV": 2, "AZJ": 2, "AVS": 2,
}


def expect(code):
    if len(code) != 4:
        return "none"
    if code in first:
        value = flags_value(first[code])
        if value & SERIAL:
            m = value & SERIAL_MASK
            if m:
                return MODE_BITS.get(m, "none")
            # (a GBA Player entry: gpSP has no mode of its own, so the cable list below may still answer)
    if code[:3] in ("AXV", "AXP"):
        return "mul_poke"
    if code[:3] in ("BPE", "BPR", "BPG"):
        return "rfu"
    if code[:3] in CABLE:
        return "cable%d" % CABLE[code[:3]]
    return "none"


serial_codes = []
for code, flags in entries:
    if flags_value(flags) & SERIAL and code not in serial_codes:
        serial_codes.append(code)
plain_codes = [c for c in first if not flags_value(first[c]) & SERIAL][:3]   # known to the table, no serial link
pokemon = [("AXVE", "mul_poke"), ("AXPE", "mul_poke"), ("BPRE", "rfu"), ("BPGE", "rfu"), ("BPEE", "rfu")]
family = [("BPRX", "rfu"), ("AXPX", "mul_poke")]   # the Pokemon family rule for codes the table does not list
unknown = [("ZZZZ", "none"), ("QQQQ", "none"), ("BPNE", "none")]
bad = ["bpre", "BPR", "BPRE1", "B PR", ""]   # lower case, 3 and 5 characters, a space, empty: none, whatever the rule says

check("the table has %d codes with FLAGS_SERIAL; the rule agrees with the explicit Pokemon codes" % len(serial_codes),
      len(serial_codes) > 0 and all(expect(c) == m for c, m in pokemon))
check("BPRX and AXPX are not in the table, so the family rule decides them",
      all(c not in first for c, _ in family))
check("the plain codes checked are in the table without FLAGS_SERIAL: %s" % " ".join(plain_codes), len(plain_codes) == 3)

cable = [("AZLE", "cable4"), ("A7KE", "cable4"), ("AMKE", "cable4"), ("AFZE", "cable4"), ("ASOP", "cable4"),
         ("AFXE", "cable2"), ("AGSE", "cable2"), ("AGFE", "cable2"), ("BDVP", "cable2"), ("AZJP", "cable2")]
cases = [(c, expect(c)) for c in serial_codes] + pokemon + family + cable + [(c, expect(c)) for c in plain_codes] + unknown
cases += [(c, "none") for c in bad]

def esc(s):
    out = ""
    for b in s.encode():
        if b < 0x21 or b in (0x25, 0x3D, 0x7F):   # bytes under 0x21, '%', '=' and 0x7F
            out += "%%%02X" % b
        else:
            out += chr(b)
    return out


CHUNK = 200
ran = 0
for start in range(0, len(cases), CHUNK):
    part = cases[start:start + CHUNK]
    args = [c for c, _ in part]
    p = subprocess.run([BIN, "--link-query"] + args, capture_output=True)
    lines = p.stdout.decode("utf-8", "replace").split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    want = ["LINK code=%s mode=%s" % (esc(c), m) for c, m in part]
    ok_head = len(lines) >= 2 and re.match(r"^LINKQ proto=1 core=%s version=\S+$" % re.escape(CORE), lines[0])
    ran += len(part)
    check("%d codes (from %d): exit 0 (%d)" % (len(part), start, p.returncode), p.returncode == 0)
    check("%d codes: stderr empty" % len(part), p.stderr == b"")
    check("%d codes: the header is LINKQ proto=1 core=%s version=<...>" % (len(part), CORE), bool(ok_head))
    check("%d codes: one LINK line per code, in order, with the expected mode and escapes, then LINK_END n=%d"
          % (len(part), len(part)), lines[1:-1] == want and lines[-1] == "LINK_END n=%d" % len(part))
    for (c, m), line in zip(part, lines[1:-1]):
        if line != "LINK code=%s mode=%s" % (esc(c), m):
            print("     %r: got %r, want mode %s" % (c, line, m))
check("%s: %d answers in all" % (CORE, ran), ran == len(cases))

# the limits and the empty call: a usage error, nothing on stdout
p = subprocess.run([BIN, "--link-query"], capture_output=True)
check("no code: exit non-zero, nothing on stdout", p.returncode != 0 and p.stdout == b"")
p = subprocess.run([BIN, "--link-query"] + ["TSTX"] * 257, capture_output=True)
check("257 codes: exit non-zero, nothing on stdout", p.returncode != 0 and p.stdout == b"")

sys.exit(fail)
