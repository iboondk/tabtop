#!/usr/bin/env python3
# resolve pcsample output using debug symbols where available (/usr/lib/debug/...)
import sys, os, subprocess, bisect, collections
cache = {}
def syms(path):
    if path in cache: return cache[path]
    cands = ["/usr/lib/debug" + path + ".debug", "/usr/lib/debug" + os.path.realpath(path) + ".debug", path]
    out = {}
    for c in cands:
        if not os.path.exists(c): continue
        for args in (["nm", "--defined-only", c], ["nm", "-D", "--defined-only", c]):
            r = subprocess.run(args, capture_output=True, text=True).stdout
            for line in r.splitlines():
                p = line.split()
                if len(p) >= 3 and p[1] in "tTwW":
                    try: out[int(p[0], 16) & ~1] = p[2]
                    except ValueError: pass
        if out: break
    ks = sorted(out); cache[path] = (ks, [out[k] for k in ks]); return cache[path]
agg = collections.Counter(); tot = 0
for line in open(sys.argv[1]):
    if line.startswith("#"): continue
    n, name, off = line.split(); n = int(n); off = int(off, 16)
    if not name.startswith("/"): agg[name] += n; tot += n; continue
    ks, ns = syms(name); i = bisect.bisect_right(ks, off) - 1
    agg[os.path.basename(name) + ":" + (ns[i] if i >= 0 else "?")] += n; tot += n
for k, v in agg.most_common(int(sys.argv[2]) if len(sys.argv) > 2 else 25): print("%5.1f%% %s" % (100.0 * v / tot, k))
