#!/usr/bin/env python3
"""cost.py CASE...: seconds and peak memory of Vulkan cases on the laptop shim (one process each), and what the
compiler logged. For cases that time out or run out of memory on the phone."""
import os, re, resource, subprocess, sys, time
here = os.path.dirname(os.path.abspath(__file__))
for c in sys.argv[1:]:
    env = dict(os.environ, Q=os.environ.get('Q', '/tmp/cost.qpa'), T=os.environ.get('T', '200'))
    t = time.time()
    p = subprocess.Popen([here + '/vk1.sh', c], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, text=True, errors='replace')
    peak, out = 0, []
    import threading
    th = threading.Thread(target=lambda: out.extend(p.stdout)); th.start()
    while p.poll() is None:
        for l in subprocess.run(['ps', '-eo', 'rss,args'], capture_output=True, text=True).stdout.splitlines():
            if 'deqp-vk -n ' + c in l and 'timeout' not in l:
                peak = max(peak, int(l.split()[0]))
        time.sleep(0.1)
    th.join()
    log = [re.sub(r"'.*?'", '', l.strip()) for l in out if re.search(r'spilled|compiled again|refused|spill rounds|ssas', l)]
    print(f'{time.time()-t:7.1f} s {peak/1024:7.0f} MB  {c}')
    for l in log[:6]:
        print('        ', l[:150])
