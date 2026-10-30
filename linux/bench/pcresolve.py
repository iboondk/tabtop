#!/usr/bin/env python3
# pcresolve.py samples.txt : aggregate pcsample output by (module, nearest preceding symbol) using nm -D / nm.
# Assumes text vaddr == file offset (true for the first PT_LOAD of typical ARM ELF .so / PIE files).
import collections, subprocess, sys, bisect, os

def syms(path):
    out = {}
    for args in (["nm", "-D", "--defined-only", path], ["nm", "--defined-only", path]):
        try:
            r = subprocess.run(args, capture_output=True, text=True, timeout=30).stdout
        except Exception:
            continue
        for line in r.splitlines():
            p = line.split()
            if len(p) >= 3 and p[1] in "tTwWiI":
                try:
                    out[int(p[0], 16) & ~1] = p[2]
                except ValueError:
                    pass
    keys = sorted(out)
    return keys, [out[k] for k in keys]

cache = {}
agg = collections.Counter()
mod = collections.Counter()
hdr = ""
for line in open(sys.argv[1]):
    if line.startswith("#"):
        hdr = line.strip(); continue
    n, name, off = line.split()
    n = int(n); off = int(off, 16)
    base = os.path.basename(name)
    mod[base] += n
    if name.startswith("/") and os.path.exists(name):
        if name not in cache:
            cache[name] = syms(name)
        keys, names = cache[name]
        i = bisect.bisect_right(keys, off) - 1
        s = names[i] if i >= 0 else "?"
    else:
        s = "?"
    agg[(base, s)] += n
tot = sum(agg.values()) or 1
print(hdr)
print("-- by module (running samples)")
for m, n in mod.most_common(12):
    print(f"{100*n/tot:5.1f}%  {m}")
print("-- by symbol")
for (m, s), n in agg.most_common(30):
    print(f"{100*n/tot:5.1f}%  {m:28s} {s}")
