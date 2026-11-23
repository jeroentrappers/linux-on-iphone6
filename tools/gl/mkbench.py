#!/usr/bin/env python3
# mkbench.py ROOT OUT.tgz: the benchmark bundle for the phone (glmark2-es2-drm, vkmark, kmscube, their libraries from
# the Alpine root ROOT; Mesa's GL / Vulkan / gbm and libraries the phone already has left out), run with the bundle's
# musl loader: ld-musl-aarch64.so.1 --library-path /tmp/vk:/tmp/bench/usr/lib:/tmp/bench/lib ...
import os, subprocess, sys
R, out = sys.argv[1], sys.argv[2]
skip = {'libEGL.so.1', 'libGLESv2.so.2', 'libgbm.so.1', 'libvulkan.so.1', 'libGL.so.1', 'libdrm.so.2', 'libexpat.so.1',
        'libz.so.1', 'libstdc++.so.6', 'libgcc_s.so.1'}
roots = ['usr/bin/glmark2-es2-drm', 'usr/bin/vkmark', 'usr/bin/kmscube'] + \
        ['usr/lib/vkmark/' + f for f in ('display.so', 'headless.so')]
def find(lib):
    for d in ('lib', 'usr/lib'):
        if os.path.exists(os.path.join(R, d, lib)):
            return os.path.join(d, lib)
need, todo, files = set(), list(roots), set(roots)
while todo:
    f = todo.pop()
    o = subprocess.run(['llvm-readelf', '-d', os.path.join(R, f)], capture_output=True, text=True).stdout
    for l in o.splitlines():
        if 'NEEDED' in l:
            lib = l.split('[')[1].split(']')[0]
            if lib in skip or lib.startswith('libc.musl'):
                continue
            p = find(lib)
            if p and p not in files:
                files.add(p)
                todo.append(p)
            elif not p:
                need.add(lib)
print('missing', need, len(files), 'files')
lst = sorted(files) + ['lib/ld-musl-aarch64.so.1', 'usr/share/glmark2', 'usr/share/vkmark']
subprocess.run(['tar', '-C', R, '-czhf', out, '-T', '-'], input='\n'.join(lst) + '\n', text=True, check=True)
