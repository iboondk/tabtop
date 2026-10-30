#!/usr/bin/env python3
"""Linker shim: rustc on the Mac (no ELF linker available) -> GNU ld on the tablet.
Used as `-C linker=devld.py` (gcc flavor, dynamic musl) - gcc runs on the tablet.
Every input file is pushed to the device, -l libs are resolved here against -L dirs,
ld runs inside the Alpine chroot and the output is pulled back."""
import os, shlex, subprocess, sys, tempfile

ADB = [os.environ.get("ADB","adb")] + (["-s", os.environ["ANDROID_SERIAL"]] if os.environ.get("ANDROID_SERIAL") else [])
REMOTE_BASE = "/data/alpine/tmp/devld"


def expand(args):
    out = []
    for a in args:
        if a.startswith("@") and os.path.isfile(a[1:]):
            with open(a[1:]) as f:
                out.extend(shlex.split(f.read()))
        else:
            out.append(a)
    return out


def main():
    args = expand(sys.argv[1:])
    libdirs = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-L":
            libdirs.append(args[i + 1]); i += 2; continue
        if a.startswith("-L"):
            libdirs.append(a[2:])
        i += 1
    job = f"{os.getpid()}"
    rdir = f"{REMOTE_BASE}/{job}"
    chroot_dir = f"/tmp/devld/{job}"
    files = []      # (local, remote-name)
    new = []
    out_path = None
    static = False

    def ship(path):
        name = f"{len(files)}_{os.path.basename(path)}"
        files.append((path, name))
        return f"{chroot_dir}/{name}"

    i = 0
    while i < len(args):
        a = args[i]
        if a == "-o":
            out_path = args[i + 1]
            new += ["-o", f"{chroot_dir}/out"]
            i += 2
            continue
        if a == "-L":
            i += 2
            continue
        if a.startswith("-L"):
            i += 1
            continue
        if a in ("-Bstatic", "-static"):
            static = True
        if a == "-Bdynamic":
            static = False
        if a.startswith("-l"):
            name = a[2:]
            found = None
            cands = [name[1:]] if name.startswith(":") else ([f"lib{name}.a"] if static else [f"lib{name}.so", f"lib{name}.a"])
            for d in libdirs:
                for c in cands:
                    p = os.path.join(d, c)
                    if os.path.isfile(p):
                        found = p
                        break
                if found:
                    break
            new.append(ship(found) if found else a)   # unresolved: let device ld search its own paths
            i += 1
            continue
        if not a.startswith("-") and os.path.isfile(a):
            new.append(ship(a))
            i += 1
            continue
        new.append(a)
        i += 1

    tmp = tempfile.mkdtemp()
    for local, name in files:
        os.link(local, os.path.join(tmp, name)) if False else None
        subprocess.run(["cp", local, os.path.join(tmp, name)], check=True)
    tarf = tmp + ".tar"
    subprocess.run(["tar", "cf", tarf, "-C", tmp, "."], check=True)
    subprocess.run(ADB + ["shell", f"rm -rf {rdir}; mkdir -p {rdir}"], check=True)
    subprocess.run(ADB + ["push", tarf, f"{rdir}/in.tar"], check=True, stdout=subprocess.DEVNULL)
    driver = os.environ.get("DEVLD_DRIVER", "gcc")
    cmd = " ".join(shlex.quote(x) for x in [driver] + new)
    script = f"cd {chroot_dir} && tar xf in.tar && rm in.tar && {cmd}"
    r = subprocess.run(ADB + ["shell", f"chroot /data/alpine /bin/sh -c {shlex.quote('export PATH=/usr/bin:/bin; ' + script)}; echo EXIT=$?"],
                       capture_output=True, text=True)
    out = r.stdout + r.stderr
    ok = "EXIT=0" in out
    sys.stderr.write(out.replace("EXIT=0", "").strip() + ("\n" if out.strip() else ""))
    if ok:
        subprocess.run(ADB + ["pull", f"{rdir}/out", out_path], check=True, stdout=subprocess.DEVNULL)
        os.chmod(out_path, 0o755)
    subprocess.run(ADB + ["shell", f"rm -rf {rdir}"])
    subprocess.run(["rm", "-rf", tmp, tarf])
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
