#!/usr/bin/env python3
"""Reduce a dEQP transform feedback case's shaders to what still hangs the 6s GPU.

usage: tools/xfbprobe/reduce.py VS FS CAPTURED   (CAPTURED: comma-separated varyings, kept)
Greedy: drops one uncaptured varying at a time (its declarations, its assignment, its fragment use) and keeps the
removal when the program still hangs. Each try runs tools/xfbprobe/xfbfile on the phone (orchard exec) and counts
"resetting the GPU" in dmesg. Prints the reduced shaders at the end and writes them next to the inputs (.min).
"""
import re
import subprocess
import sys

ECID = "001c602c00d26c26"
ENV = ("HOME=/tmp MESA_SHADER_CACHE_DISABLE=true VK_DRIVER_FILES=/run/cts6s/vk/powervr_icd.json "
       "PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/run/cts6s/vk:/run/cts6s/usr/lib "
       "MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless")


def run(cmd, timeout=120):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout).stdout


def push(local, remote):
    run(["orchard", "push", "--ecid", ECID, local, remote])


def hangs(vs, fs, captured, tag):
    open(f"/tmp/claude-1000/xfbr.vert", "w").write(vs)
    open(f"/tmp/claude-1000/xfbr.frag", "w").write(fs)
    push("/tmp/claude-1000/xfbr.vert", "/run/r.vert")
    push("/tmp/claude-1000/xfbr.frag", "/run/r.frag")
    out = run(["timeout", "-k", "5", "90", "orchard", "exec", "--ecid", ECID, "--", "sh", "-c",
               f'n0=$(dmesg | grep -c "resetting the GPU"); timeout 40 env {ENV} /lib/ld-musl-aarch64.so.1 '
               f'/run/xfbfile /run/r.vert /run/r.frag {captured} >/dev/null 2>&1; '
               f'echo resets $(( $(dmesg | grep -c "resetting the GPU") - n0 ))'])
    m = re.search(r"resets (\d+)", out)
    hung = bool(m and int(m.group(1)))
    print(f"  {tag}: {'HANG' if hung else 'ok'}", flush=True)
    return hung


def drop(src, var):
    word = re.compile(r"\b" + re.escape(var) + r"\b")
    return "".join(l for l in src.splitlines(True) if not word.search(l))


def main():
    vs, fs, captured = open(sys.argv[1]).read(), open(sys.argv[2]).read(), sys.argv[3]
    keep = set(captured.split(","))
    varyings = sorted(set(re.findall(r"\bout\s+\w+\s+\w+\s+(v_var\d+)", vs)) - keep,
                      key=lambda v: int(v[5:]))
    if not hangs(vs, fs, captured, "original"):
        sys.exit("the original does not hang")
    for v in varyings:
        nvs, nfs = drop(vs, v), drop(fs, v)
        if hangs(nvs, nfs, captured, f"without {v}"):
            vs, fs = nvs, nfs
    open(sys.argv[1] + ".min", "w").write(vs)
    open(sys.argv[2] + ".min", "w").write(fs)
    print(vs)
    print(fs)


if __name__ == "__main__":
    main()
