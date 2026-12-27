#!/usr/bin/env python3
"""perfsym.py SCRIPT.gz [N]: functions by inclusive and self time of a phone profile, with the laptop's symbols.
On the phone: perf record -F 300 -g -o x.data -p PID -- sleep 12
              perf script -i x.data -F comm,ip,dso --show-mmap-events | gzip > x.gz   (then fetch-results.sh)
The driver and OpenGL library on the phone must be the ones now in mesa-arm / mesa-arm-zink."""
import bisect, collections, gzip, os, re, subprocess, sys
top = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../.."))
libs = {"libvulkan_powervr_mesa.so": top + "/mesa-arm/src/imagination/vulkan/libvulkan_powervr_mesa.so",
        "libgallium-27.0.0-devel.so": top + "/mesa-arm-zink/src/gallium/targets/dri/libgallium-27.0.0-devel.so"}
N = int(sys.argv[2]) if len(sys.argv) > 2 else 45
sym, load = {}, {}
for n, p in libs.items():
    r = []
    for l in subprocess.run(["llvm-nm", "-C", "--defined-only", p], capture_output=True, text=True).stdout.splitlines():
        a, t, s = l.split(None, 2)
        if t in "tTwW" and not s.startswith("$"): r.append((int(a, 16), s))
    r.sort(); sym[n] = ([a for a, _ in r], [s for _, s in r])
    for l in subprocess.run(["llvm-readelf", "-lW", p], capture_output=True, text=True).stdout.splitlines():
        f = l.split()
        if f and f[0] == "LOAD" and "E" in "".join(f[6:-1]): load[n] = int(f[2], 16) - int(f[1], 16)
maps = []
def name(ip, dso):
    b = os.path.basename(dso)
    if b in sym:
        for s, z, off, n in maps:
            if n == b and s <= ip < s + z:
                a, names = sym[b]; i = bisect.bisect_right(a, ip - s + off + load.get(b, 0)) - 1
                return names[i] if i >= 0 else b
    return "[%s]" % b.strip("[]")
incl, self_, n, st = collections.Counter(), collections.Counter(), 0, []
def flush():
    global n
    if st:
        n += 1; self_[st[0]] += 1
        for f in set(st): incl[f] += 1
        st.clear()
for l in gzip.open(sys.argv[1], "rt", errors="replace"):
    m = re.search(r"MMAP2 .*\[(0x[0-9a-f]+)\((0x[0-9a-f]+)\) @ (0x[0-9a-f]+|0) .* r-xp (\S+)", l)
    if m: maps.append((int(m[1], 16), int(m[2], 16), int(m[3], 16), os.path.basename(m[4]))); continue
    m = re.match(r"\s+([0-9a-f]+) .*?\((.*)\)\s*$", l)
    if m: st.append(name(int(m[1], 16), m[2]))
    else: flush()
flush()
for t, c in (("inclusive", incl), ("self", self_)):
    print("== %s (%d samples)" % (t, n))
    for f, k in c.most_common(N): print("%5.1f%%  %s" % (100 * k / n, f[:110]))
