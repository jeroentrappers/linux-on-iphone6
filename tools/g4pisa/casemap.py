#!/usr/bin/env python3
# casemap.py: which CTS cases contain which A8 instruction shapes, to run only the cases a change can affect.
#   casemap.py build OUT.json CENSUS_DIR...   index a census (tools/shim/census.sh): its code.jsonl lines, tied to
#                                              cases by run.log's 'g4p codedump' markers (G4P_CODEDUMP_MARK)
#   casemap.py cases OUT.json QUERY...         the cases whose programs contain an instruction matching every QUERY:
#       form=NAME     an a8isa.py form name (e.g. form=alu2), w0=HEX / w0mask=HEX:HEX  word 0 (masked),
#       words=W,W..   an instruction starting with these 16-bit words, as re/ notes write them (words=0198,0300)
#       hex=HEX       a byte string anywhere in the program (little-endian: the word 0198 is hex=9801),
#       stage=N       0 vertex, 4 fragment, 5 compute
#       op=V          the decoded op field
#   casemap.py forms OUT.json                  the forms with their case counts (what a query can name)
# Cases print one per line (a case list for tools/cts/phone-run.sh). Programs compiled once and reused by later
# cases in the same process (Zink's internal clears / blits) count for the case that compiled them only.
import json, os, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a8isa

def build(out, dirs):
    progs = []   # {case, stage, name, usc}
    for d in dirs:
        code, bad = {}, 0
        for l in open(os.path.join(d, 'code.jsonl')):
            try:
                c = json.loads(l)
            except ValueError:
                bad += 1
                continue
            code[c.get('seq')] = c
        case, seen = None, 0
        for l in open(os.path.join(d, 'run.log'), errors='replace'):
            if l.startswith('Test case '):
                case = l.split("'")[1]
            elif l.startswith('g4p codedump'):
                seq = l.split()[2] if len(l.split()) > 2 else None
                c = code.get(seq)
                if c:
                    progs.append({'case': case, 'stage': c['stage'], 'name': c['name'], 'usc': c['usc']})
                    seen += 1
        print('%s: %d of %d programs tied to cases%s' % (d, seen, len(code), ', %d bad lines' % bad if bad else ''),
              file=sys.stderr)
    json.dump(progs, open(out, 'w'))
    print('%d programs, %d cases' % (len(progs), len({p['case'] for p in progs})))

def insts(usc):
    for _, ws in a8isa.seg.split(bytes.fromhex(usc)):
        if ws in ([0x0000], [0xc000]):
            continue
        yield ws

def match(ws, qs):
    f, vals, res = a8isa.decode(ws)
    for k, v in qs:
        if k == 'form' and (not f or f.name != v):
            return False
        if k == 'w0' and ws[0] != int(v, 16):
            return False
        if k == 'w0mask':
            m, x = (int(t, 16) for t in v.split(':'))
            if ws[0] & m != x:
                return False
        if k == 'op' and str(vals.get('op')) != v and hex(vals.get('op', -1)) != v:
            return False
        if k == 'words':
            w = [int(t, 16) for t in v.split(',')]
            if ws[:len(w)] != w:
                return False
    return True

def cases(idx, query):
    qs = [q.split('=', 1) for q in query]
    hexq = [v.lower() for k, v in qs if k == 'hex']
    stage = [int(v) for k, v in qs if k == 'stage']
    iq = [(k, v) for k, v in qs if k not in ('hex', 'stage')]
    hit = set()
    for p in json.load(open(idx)):
        if p['case'] in hit or (stage and p['stage'] not in stage):
            continue
        if hexq and not all(h in p['usc'] for h in hexq):
            continue
        if not iq or any(match(ws, iq) for ws in insts(p['usc'])):
            hit.add(p['case'])
    for c in sorted(c for c in hit if c):
        print(c)

def forms(idx):
    n = collections.defaultdict(set)
    for p in json.load(open(idx)):
        for ws in insts(p['usc']):
            f, _, _ = a8isa.decode(ws)
            n[f.name if f else '?'].add(p['case'])
    for k, v in sorted(n.items(), key=lambda x: -len(x[1])):
        print('%6d cases  %s' % (len(v), k))

if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) >= 3 and a[0] == 'build':
        build(a[1], a[2:])
    elif len(a) >= 2 and a[0] == 'cases':
        cases(a[1], a[2:])
    elif len(a) == 2 and a[0] == 'forms':
        forms(a[1])
    else:
        print(open(__file__).read().split('\nimport')[0]); sys.exit(2)
