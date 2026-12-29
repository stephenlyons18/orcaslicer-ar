#!/usr/bin/env python3
"""Two G-code files of one project, one of them sliced by the desktop. usage: gcode_compare.py <ours> <desktop's>
Every printed line is compared: its feature, layer and end points (within 0.05 mm: a wall ends that much earlier where its seam is). Exit 0 if both files print the same lines; the order
of the lines, the settings and the header are only shown. Different versions of Orca place seams, chain infill and estimate times
differently, so a difference between versions is no proof of a fault: compare with sparse_infill_density=0% too, and read what changed."""
import math, re, sys
from collections import defaultdict


def read(path):
    lines = open(path, encoding="utf-8", errors="replace").read().replace("\r", "").split("\n"); moves, settings, info, thumb, conf = [], {}, {}, False, False
    for l in lines:
        if "THUMBNAIL_BLOCK_START" in l or l.startswith("; thumbnail begin"): thumb = True
        if "CONFIG_BLOCK_START" in l: conf = True
        if thumb or l.startswith(";") or not l.strip():
            m = re.match(r"; (.+?)\s*[=:]\s*(.*)", l)
            if m and not thumb: (settings if conf else info)[m[1]] = m[2]
        else: moves.append(l.split(";")[0].rstrip())
        if "THUMBNAIL_BLOCK_END" in l or l.startswith("; thumbnail end"): thumb = False
        if "CONFIG_BLOCK_END" in l: conf = False
    return moves, settings, info, sum(l.startswith("; CHANGE_LAYER") or l.startswith(";LAYER_CHANGE") for l in lines)


def measured(moves):
    """Extruded filament (mm) and the box of the extruding moves."""
    e, at, lo, hi, relative, last = 0.0, {"X": 0.0, "Y": 0.0, "Z": 0.0}, [1e9] * 3, [-1e9] * 3, False, 0.0
    for l in moves:
        w = l.split()
        if not w: continue
        if w[0] == "M83": relative = True
        elif w[0] == "M82": relative = False
        elif w[0] == "G92" and "E0" in w: last = 0.0
        elif w[0] in ("G0", "G1", "G2", "G3"):
            v = {x[0]: float(x[1:]) for x in w[1:] if re.fullmatch(r"[XYZEFIJ]-?\d*\.?\d+", x)}; at.update({k: v[k] for k in "XYZ" if k in v})
            if "E" in v:
                d = v["E"] if relative else v["E"] - last; last = v["E"]; e += d
                if d > 0 and ("X" in v or "Y" in v): lo = [min(a, at[k]) for a, k in zip(lo, "XYZ")]; hi = [max(a, at[k]) for a, k in zip(hi, "XYZ")]
    return e, lo, hi


def printed(path):
    """{(layer, feature): its lines in order}, each line as its two ends."""
    at, layer, feature, out = {"X": 0.0, "Y": 0.0}, 0, "", defaultdict(list)
    for l in open(path, encoding="utf-8", errors="replace"):
        l = l.strip(); m = re.match(r"; ?(?:FEATURE: |TYPE:)(.*)", l)
        if l in ("; CHANGE_LAYER", ";LAYER_CHANGE"): layer += 1
        if m: feature = m[1]
        if not re.match(r"G[0123] ", l): continue
        v = {x[0]: float(x[1:]) for x in l.split(";")[0].split()[1:] if re.fullmatch(r"[XYE]-?\d*\.?\d+", x)}
        a = (at["X"], at["Y"]); at.update({k: v[k] for k in "XY" if k in v}); b = (at["X"], at["Y"])
        if v.get("E", 0) > 0 and a != b: out[layer, feature].append((a, b))
    return out


def unmatched(x, y, near=0.05):
    """How many lines have no counterpart with the same two ends (in either direction) in the other file."""
    cells, rest = defaultdict(list), 0; cell = lambda p: (int(p[0] // 0.1), int(p[1] // 0.1))
    for l in y:
        for e in {cell(l[0]), cell(l[1])}: cells[e].append([l, True])
    used = set()
    for a, b in x:
        c = cell(a); found = None
        for i in (-1, 0, 1):
            for j in (-1, 0, 1):
                for item in cells.get((c[0] + i, c[1] + j), ()):
                    (p, q) = l = item[0]
                    if id(l) not in used and (max(math.dist(a, p), math.dist(b, q)) <= near or max(math.dist(a, q), math.dist(b, p)) <= near): found = l; break
                if found: break
            if found: break
        if found: used.add(id(found))
        else: rest += 1
    return rest + len(y) - len(used)


def compare(ours, desktop):
    (a, sa, ia, la), (b, sb, ib, lb) = read(ours), read(desktop); pa, pb = printed(ours), printed(desktop)
    print(f"layers    {la} | {lb}"); print(f"commands  {len(a)} | {len(b)}, {'every one the same' if a == b else 'different'}")
    for name, x in zip(("ours", "desktop"), (a, b)): e, lo, hi = measured(x); print(f"{name:9} {e:.2f} mm of filament, printed from {[round(v, 3) for v in lo]} to {[round(v, 3) for v in hi]}")
    for title, x, y in (("header", ia, ib), ("setting", sa, sb)):
        for k in sorted(set(x) | set(y)):
            if x.get(k) != y.get(k): print(f"{title:9} {k}: {x.get(k)} | {y.get(k)}"[:220])
    rows, same = defaultdict(lambda: [0, 0, 0, 0]), la == lb
    for k in set(pa) | set(pb):
        x, y = pa.get(k, []), pb.get(k, []); r = rows[k[1]]; n = unmatched(x, y); same = same and not n
        r[0] += len(x); r[1] += len(y); r[2] += n; r[3] += len(x) != len(y) or any(max(math.dist(a, c), math.dist(b, d)) > 0.005 for (a, b), (c, d) in zip(x, y))
    for k, (x, y, n, o) in sorted(rows.items()): print(f"{k:26} {x} | {y} lines, {n} not in both" + (f"; another order or direction in {o} layers" if o and not n else ""))
    print("both print the same lines" if same else "THEY PRINT DIFFERENT LINES"); return same


if __name__ == "__main__": sys.exit(0 if compare(sys.argv[1], sys.argv[2]) else 1)
