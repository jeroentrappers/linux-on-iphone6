#!/usr/bin/env python3
"""stage-hunks.py FILE WORD [WORD...]: stage FILE as it is in the work tree but without the changes whose hunk contains one
of the words (they belong to a later commit). Whole hunks with context: git diff -U1."""
import subprocess, sys, tempfile, os
f, words = sys.argv[1], sys.argv[2:]
run = lambda *a, **k: subprocess.run(a, capture_output=True, text=True, **k)
d = run('git', 'diff', 'HEAD', '-U1', '--src-prefix=a/', '--dst-prefix=b/', '--', f).stdout
head, *h = d.split('\n@@ ')
later = [x for x in h if any(w in x for w in words)]
t = tempfile.mkdtemp()
p = os.path.join(t, 'file')
open(p, 'w').write(open(f).read())
if later:
    patch = head + ''.join('\n@@ ' + x.rstrip('\n') for x in later) + '\n'
    r = subprocess.run(['patch', '-R', '-F0', '--no-backup-if-mismatch', p], input=patch, text=True, capture_output=True)
    if r.returncode or 'offset' in r.stdout:
        print(r.stdout)
    if r.returncode:
        sys.exit(1)
mode = run('git', 'ls-files', '-s', f).stdout.split()[0]
blob = run('git', 'hash-object', '-w', '--path=' + f, p).stdout.strip()
subprocess.run(['git', 'update-index', '--cacheinfo', f'{mode},{blob},{f}'], check=True)
print(f, 'left out', len(later), 'of', len(h), 'hunks')
