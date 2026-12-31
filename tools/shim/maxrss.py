#!/usr/bin/env python3
# Run a command; print its children's peak RSS (MB) and wall time to stderr. Usage: maxrss.py CMD...
import resource, subprocess, sys, time
t = time.time(); r = subprocess.run(sys.argv[1:], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
print(f"maxrss {resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss // 1024} MB, {time.time() - t:.1f} s, exit {r.returncode}", file=sys.stderr)
