#!/usr/bin/env python3
"""drop-switches.py [--write] NAME...: remove G4P_ switches that are off by default from src/imagination.

Only shapes that cannot change what happens with the switch unset are edited; a switch with any other use is left
alone and reported. With the switch unset g4p_opt(NAME) is NULL, so
    A && !g4p_opt(X)   -> A          (a term of an && chain that is always true)
    A || g4p_opt(X)    -> A          (a term of an || chain that is always false)
    if (!g4p_opt(X)) S -> S, if (g4p_opt(X)) S -> nothing (no else)
    g4p_opt(X) ? A : B -> B
    = / return !g4p_opt(X); -> true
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

def match(s, i):
    """the index after the bracket that closes s[i]; comments and strings skipped"""
    o = s[i]; c = {'(': ')', '{': '}'}[o]; d = 0
    while i < len(s):
        if s.startswith('/*', i):
            i = s.index('*/', i) + 2
            continue
        if s[i] in '"\'':
            q = s[i]; i += 1
            while s[i] != q:
                i += 2 if s[i] == '\\' else 1
        elif s[i] == o:
            d += 1
        elif s[i] == c:
            d -= 1
            if not d:
                return i + 1
        i += 1

def statement(s, i):
    """the end of the plain statement that starts at s[i], or None (a nested if / for / while / else)"""
    if re.match(r'(if|for|while|do|switch|else|list_|nir_foreach|pco_foreach|util_dyn|u_foreach|BITSET_)', s[i:]):
        return None
    while s[i] != ';':
        if s.startswith('/*', i):
            i = s.index('*/', i) + 2
        elif s[i] in '({':
            i = match(s, i)
        else:
            i += 1
    return i + 1

def guarded(s, m):
    """if ([!]g4p_opt(X)) with a statement or a block and no else"""
    a, b = m.span()
    neg = m.group(0).startswith('!')
    h = re.search(r'\n([ \t]*)if \($', s[:a])
    if not h or s[b] != ')':
        return None
    start, ind = h.start() + 1, h.group(1)
    t = re.match(r'\)(?:[ \t]*/\*[^\n]*?\*/)?\s*', s[b:])
    i = b + t.end()
    if s[i] == '{':
        end = match(s, i); body = s[i + 1:end - 1].strip('\n').rstrip()
    else:
        end = statement(s, i)
        if end is None:
            return None
        body = s[s.rfind('\n', 0, i) + 1:end]
        if '\n' not in s[b:i]:
            return None
    if re.match(r'\s*else\b', s[end:]):
        return None
    if not neg:
        rest = s[end:]
        return s[:start] + (rest[1:] if rest.startswith('\n') else rest)
    lines = body.split('\n')
    first = next(l for l in lines if l.strip())
    cut = len(first) - len(first.lstrip()) - len(ind)
    if cut < 0 or any(l.strip() and l[:cut].strip() for l in lines):
        return None
    return s[:start] + '\n'.join(l[cut:] if l.strip() else l for l in lines) + s[end:]

def ternary(s, m):
    a, b = m.span()
    neg = m.group(0).startswith('!')
    t = re.match(r'\s*\?\s*', s[b:])
    if not t or not (re.search(r'(\(|,|[^=!<>]=)\s*$', s[:a]) or re.search(r'\breturn\s*$', s[:a])):
        return None
    i = j = b + t.end()
    d = 0
    while not (s[i] == ':' and d == 0):          # the middle operand
        if s[i] == '(':
            i = match(s, i)
            continue
        if s[i] == '?':
            d += 1
        elif s[i] == ':':
            d -= 1
        elif s[i] in ';{}':
            return None
        i += 1
    mid = s[j:i].rstrip()
    k = i + 1
    while s[k] not in ',;)':
        k = match(s, k) if s[k] == '(' else k + 1
    keep = mid if neg else s[i + 1:k].strip()
    return s[:a] + keep + s[k:]

def one(s, m):
    """s without the term m, or None when its shape is not a provable one"""
    a, b = m.span()
    neg = m.group(0).startswith('!')
    for f in (guarded, ternary):
        u = f(s, m)
        if u is not None:
            return u
    if re.match(r'\s*;', s[b:]) and re.search(r'([^=!<>]=|\breturn)\s*$', s[:a]):
        return s[:a] + ('true' if neg else 'false') + s[b:]
    if not neg and re.match(r' == NULL,', s[b:]) and re.search(r'=\s*$', s[:a]):
        return s[:a] + 'true' + s[b + 8:]
    l, r = ops_around(s, a, b)
    good = '&&' if neg else '||'
    ends = (')', ';', ',', '?')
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
        # a list of names in strings: the entry goes
        orig, s = s, re.sub(r'(\s*)"G4P_' + n + r'",(?=[ \n])', '', s)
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
        if t != orig:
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
