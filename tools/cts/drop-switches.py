#!/usr/bin/env python3
"""drop-switches.py [--write] NAME...: remove G4P_ switches that are off by default from src/imagination.

Only shapes that cannot change what happens with the switch unset are edited; a switch with any other use is left
alone and reported. With the switch unset g4p_opt(NAME) is NULL, so
    A && !g4p_opt(X)   -> A          (a term of an && chain that is always true)
    A || g4p_opt(X)    -> A          (a term of an || chain that is always false)
    if (!g4p_opt(X)) S -> S is NOT done here (needs the block moved): reported
"""
import re, subprocess, sys, os
top = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../mesa')
os.chdir(top)
write = '--write' in sys.argv
names = [a for a in sys.argv[1:] if not a.startswith('--')]
tab = 'src/imagination/common/pvr_apple_options.h'
files = [f for f in subprocess.run(['git', 'grep', '-lE', r'g4p_opt|G4P_'], capture_output=True, text=True).stdout.split()
         if f != tab and f.endswith(('.c', '.h', '.cl', '.build', '.py', '.cpp'))]
text = {f: open(f).read() for f in files}
W = r'\s*'

def ops_around(s, a, b):
    """the binary operators next to s[a:b] at the same parenthesis level, or the bracket / other token met"""
    left = s[:a].rstrip(); right = s[b:].lstrip()
    l = left[-2:] if left[-2:] in ('&&', '||') else left[-1:]
    r = right[:2] if right[:2] in ('&&', '||') else right[:1]
    return l, r

def one(s, m):
    """s without the term m, or None when its shape is not a provable one"""
    a, b = m.span()
    neg = m.group(0).startswith('!')
    l, r = ops_around(s, a, b)
    good = '&&' if neg else '||'
    ends = (')', ';', ',')
    if l == good and (r == good or r in ends or (neg and r == '||')):
        # drop "OP term"
        k = s[:a].rstrip()
        cut = s[:len(k) - 2].rstrip()
        # a comment must not swallow what follows
        if cut.split('\n')[-1].lstrip().startswith('//'):
            return None
        return cut + s[b:]
    if r == good and (l in ('(', '=', ',') or s[:a].rstrip().endswith('return') or (neg and l == '||')):
        rest = s[b:].lstrip()[2:].lstrip()
        return s[:a] + rest
    return None

done, left = [], []
for n in names:
    pat = re.compile(r'!?g4p_opt\(' + n + r'\)')
    new, ok, uses = {}, True, 0
    for f, s in text.items():
        if n not in s:
            continue
        # any mention beyond g4p_opt(NAME) and comments keeps the switch
        code = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
        if len(re.findall(r'\bG4P_' + n + r'\b', code)) or \
           len(re.findall(r'g4p_opt\w*\(' + n + r'\b', code)) != len(pat.findall(code)):
            ok = False
            break
        t = s
        while (m := pat.search(t)):
            u = one(t, m)
            if u is None:
                ok = False
                break
            t = u
            uses += 1
        if not ok:
            break
        if t != s:
            new[f] = t
    if ok and uses:
        text.update(new)
        done.append(n)
    else:
        left.append(n)
print(len(done), 'dropped:', *done)
print(len(left), 'left:', *left)
if write and done:
    for f in files:
        if open(f).read() != text[f]:
            open(f, 'w').write(text[f])
    s = open(tab).read()
    for n in done:
        s, k = re.subn(r'^   X\(' + n + r',.*?"\)\s*\\\n', '', s, flags=re.M | re.S)
        assert k == 1, n
    open(tab, 'w').write(s)
