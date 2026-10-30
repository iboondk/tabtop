#!/usr/bin/env python3
"""Resolve + download Alpine armv7 packages and unpack into a rootfs dir (no apk needed)."""
import io, os, re, sys, tarfile, urllib.request, shutil, gzip

BASE = "https://dl-cdn.alpinelinux.org/alpine/" + os.environ.get("ALPINE", "v3.24")
REPOS = ["main", "community"]
ARCH = "armv7"
OUT = sys.argv[1]
WANT = sys.argv[2:]
CACHE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "apk-cache")
os.makedirs(CACHE, exist_ok=True)


def get(url, dest):
    if os.path.exists(dest) and os.path.getsize(dest) > 0:
        return dest
    with urllib.request.urlopen(url, timeout=60) as r, open(dest + ".part", "wb") as f:
        shutil.copyfileobj(r, f)
    os.rename(dest + ".part", dest)
    return dest


pkgs = {}      # name -> dict
provides = {}  # virtual -> [names]
for repo in REPOS:
    idx = get(f"{BASE}/{repo}/{ARCH}/APKINDEX.tar.gz", os.path.join(CACHE, f"APKINDEX-{repo}.tar.gz"))
    with tarfile.open(idx) as t:
        data = t.extractfile("APKINDEX").read().decode()
    for block in data.split("\n\n"):
        d = {}
        for line in block.splitlines():
            if len(line) > 2 and line[1] == ":":
                d[line[0]] = line[2:]
        if "P" not in d:
            continue
        d["repo"] = repo
        pkgs[d["P"]] = d
        provides.setdefault(d["P"], []).append(d["P"])
        for p in d.get("p", "").split():
            provides.setdefault(re.split(r"[=<>~]", p)[0], []).append(d["P"])


def pick(dep):
    name = re.split(r"[=<>~]", dep)[0]
    c = provides.get(name)
    if not c:
        return None
    return name if name in pkgs else c[0]


seen, order = set(), []


def visit(n):
    if n in seen:
        return
    seen.add(n)
    for dep in pkgs[n].get("D", "").split():
        if dep.startswith("!"):
            continue
        p = pick(dep)
        if p is None:
            print("unresolved:", dep, "for", n, file=sys.stderr)
            continue
        visit(p)
    order.append(n)


for w in WANT:
    p = pick(w)
    if p is None:
        sys.exit("unknown package " + w)
    visit(p)

total = 0
out = tarfile.open(OUT, "w", format=tarfile.GNU_FORMAT)
names = set()
def add_from(t):
    for m in t:
        if m.name.startswith(".") or m.name in names:
            continue
        names.add(m.name)
        out.addfile(m, t.extractfile(m) if m.isreg() else None)
base = os.environ.get("BASETAR")
if base:
    with tarfile.open(base, "r:gz") as t:
        add_from(t)
for n in order:
    d = pkgs[n]
    fn = f"{n}-{d['V']}.apk"
    path = get(f"{BASE}/{d['repo']}/{ARCH}/{fn}", os.path.join(CACHE, fn))
    total += int(d.get("I", 0))
    with tarfile.open(path, "r:gz") as t:
        add_from(t)
    print("ok", n, d["V"], flush=True)
out.close()
print("packages:", len(order), "installed size ~%d MB" % (total // 1048576))
open(OUT + ".pkgs", "w").write("\n".join(order) + "\n")
