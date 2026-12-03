import sys, os, hashlib; sys.path.insert(0, '.')
import apfs, udif
v = apfs.Vol(apfs.vols[0][1])
out = os.path.expanduser('~/Developer/iphone6-linux/var/isp-a9/dyld')
os.makedirs(out, exist_ok=True)
base = 'System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64'
for suf in ['', '.1', '.2', '.3', '.4', '.5']:
    dst = os.path.join(out, 'dyld_shared_cache_arm64' + suf)
    if os.path.exists(dst):
        print('have', dst, os.path.getsize(dst), flush=True); continue
    d = v.read_file(v.path(base + suf))
    open(dst + '.part', 'wb').write(d); os.rename(dst + '.part', dst)
    print(suf or 'main', len(d), hashlib.sha256(d).hexdigest()[:16], flush=True)
print(udif.stats)
