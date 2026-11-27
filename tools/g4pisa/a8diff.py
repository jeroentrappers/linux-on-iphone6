#!/usr/bin/env python3
# a8diff.py - run each fragment shader twice on the laptop, as pco IR (the "shader ir after passes" listing of
# PCO_DEBUG_PRINT=fs) and as the A8 bytes pco_apple.c made of it (a8emu.FragEmu), with the same inputs, and report
# the outputs that differ: each one is a candidate encoder bug (pco_apple.c emitting a sequence that does not compute
# what the IR says).
#
#   a8diff.py collect LIST OUT [MODULE]   run a CTS case list (gles3 default, gles31) against our driver with the
#                                         no-op GPU (tools/shim/shim-run.sh): OUT/ir.log (IR + binary, stdout),
#                                         OUT/err.log, OUT/code.jsonl. Nothing touches the phone.
#   a8diff.py run OUT [-v] [--case SUBSTR] [--seeds N]
#                                         compare every (IR, binary) pair in OUT/ir.log; prints a summary, the
#                                         mismatches (case, IR group, A8 instruction, the two values) and the
#                                         programs either side could not run (with the reason)
#   a8diff.py mutate OUT [SEED]           the harness's own sensitivity: one random change per program, counted
#                                         as reported or not (changes that alter nothing are left out)
#   a8diff.py check-pcosim OUT           the IR interpreter here against tools/gl/pcosim.py on the straight-line
#                                         programs pcosim handles (an independent reading of the same listings)
#
# The IR interpreter (class IR) is the reference semantics: pcosim.py's reading of the group syntax (sources s0..s5,
# internal sources is0..is5, the phase results ft0 / ft1 / ft2 / ft4 / ft5 / ftt / fte, w0 = is4 / w1 = is5),
# extended to every op the GLES3 smoke list's fragment shaders use and to pco's structured control flow (if: the
# then-body runs where the prologue's tst.u32.z condition register is non-zero; loops: the body repeats until a break,
# an if whose then-body is only cndsm; Rogue's cndst / cndsm / cndend / br bookkeeping itself is not executed).
#
# Inputs (identical on both sides): shared registers sh0..255, varyings (per coefficient index: fitrp of cf4..15
# reads cf4, cf8, cf12), the tile colour (pixel-output reads), the pixel position (3, 5); several seeds of float and
# small-integer values. Stubs shared by both sides: samples (a8emu.smp_stub of the texture / sampler shared bases and
# u, v), derivatives (a8emu.deriv_stub). Outputs compared: po0.. (IR) against r0.. at the emit, and the discard.
#
# Known limits: float immediates print with six decimals ("%f"); each is resolved to the A8 program's immediate that
# prints the same, else the nearest f32 (an encoder error below 1e-6 in an immediate is invisible). fmad is
# a * b + c rounded once on both sides: the encoder's fmul + fadd fallback differs by an ulp and is reported as
# "ulp", not as a mismatch. Programs with ld / st / atomics, cndsm outside a break, else bodies with breaks, or ops
# not listed in IR.op_* are reported as not run (by name), never skipped silently.
import json, os, random, re, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a8emu, a8isa, seg
from a8emu import M32, f2u, u2f, ftz, s32, fop, ffma, fsat, f2int, f2h_bits, h2f_bits, one_src, Unsupported

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
CONSTS = os.path.join(TOP, 'mesa', 'src', 'imagination', 'pco', 'pco_const_imms.c')
APPLE_HOME_BASE = None   # pco temporaries from here are homes above r31 (looked up in pco_internal.h)

def const_table():
    t = {}
    for m in re.finditer(r'\{\s*(0x[0-9a-f]+),\s*(\d+),\s*(false|true),\s*(false|true)\s*\}', open(CONSTS).read()):
        if m.group(3) == 'false' and m.group(4) == 'false':
            t.setdefault(int(m.group(2)), int(m.group(1), 16))
    return t

def home_base():
    for p in ('pco_internal.h', 'pco.h', 'pco_ra.c'):
        f = os.path.join(TOP, 'mesa', 'src', 'imagination', 'pco', p)
        if os.path.exists(f):
            m = re.search(r'#define\s+PCO_APPLE_HOME_BASE\s+(\d+)', open(f).read())
            if m:
                return int(m.group(1))
    return 1 << 30

class IRError(Exception):
    pass

# --- collection ----------------------------------------------------------------------------------------------------
def collect(listfile, out, module='gles3'):
    os.makedirs(out, exist_ok=True)
    for f in ('ir.log', 'err.log', 'code.jsonl'):
        if os.path.exists(os.path.join(out, f)):
            os.remove(os.path.join(out, f))
    d = os.path.join(TOP, 'cts', 'build-gles-x86', 'modules', module)
    cases = [l.strip() for l in open(listfile) if l.strip()]
    env = dict(os.environ, HOME='/tmp', PCO_DEBUG_PRINT='fs,binary', G4P_CODEDUMP=os.path.join(out, 'code.jsonl'),
               ZINK_DEBUG='nobgc')
    for k in range(0, len(cases), 300):
        chunk = os.path.join(out, 'chunk.txt')
        open(chunk, 'w').write('\n'.join(cases[k:k + 300]) + '\n')
        with open(os.path.join(out, 'ir.log'), 'a') as so, open(os.path.join(out, 'err.log'), 'a') as se:
            subprocess.call([os.path.join(TOP, 'linux-on-iphone6', 'tools', 'shim', 'shim-run.sh'),
                             os.path.join(d, 'deqp-' + module), '--deqp-caselist-file=' + chunk,
                             '--deqp-visibility=hidden', '--deqp-log-images=disable',
                             '--deqp-log-shader-sources=disable', '--deqp-log-filename=' + os.path.join(out, 'run.qpa'),
                             '--deqp-surface-width=256', '--deqp-surface-height=256', '--deqp-surface-type=pbuffer',
                             '--deqp-gl-config-name=rgba8888d24s8ms0'], cwd=d, env=env, stdout=so, stderr=se)
        os.remove(chunk)
    print('collected: %d cases -> %s' % (len(cases), out))

def parse_hexdump(lines):
    """PCO_DEBUG_PRINT=binary's dump ('*' = the line before repeated up to the next offset)"""
    bs, prev, prev_off = bytearray(), None, None
    for ln in lines:
        m = re.match(r'^([0-9A-Fa-f]{6})\s+((?:[0-9A-Fa-f]{2}\s*)+)$', ln)
        if ln.strip() == '*':
            prev_off = 'star'
            continue
        if not m:
            if bs:
                break
            continue
        off, data = int(m.group(1), 16), bytes(int(x, 16) for x in m.group(2).split())
        if prev_off == 'star':
            while len(bs) < off:
                bs += prev
        bs += data
        prev, prev_off = data, off
    return bytes(bs)

def pairs(path):
    """[(case, IR listing, code or None)] for the fragment listings of an ir.log, in order"""
    t = open(path, errors='replace').read()
    marks = sorted([(m.start(), 'case', m.group(1)) for m in re.finditer(r"Test case '([^']+)'", t)] +
                   [(m.start(), 'ir', None) for m in re.finditer(r'shader ir after passes:', t)] +
                   [(m.start(), 'bin', None) for m in re.finditer(r'shader binary after Apple encoding:', t)])
    out, case, cur = [], '?', None
    for i, (p, k, v) in enumerate(marks):
        end = marks[i + 1][0] if i + 1 < len(marks) else len(t)
        if k == 'case':
            case, cur = v, None
        elif k == 'ir':
            ir = t[p:end]                # to the next marker (parse_ir stops at the function's closing brace)
            if 'MESA_SHADER_FRAGMENT' not in ir[:300]:
                cur = None
                continue
            cur = [case, ir, None]
            out.append(cur)
        elif k == 'bin' and cur is not None and cur[2] is None:
            body = t[p:end].splitlines()
            if any('MESA_SHADER_FRAGMENT' in l for l in body[:4]):
                cur[2] = parse_hexdump(body[4:])
            cur = None
    return out

# --- IR parsing ----------------------------------------------------------------------------------------------------
PHASES = ('p0', 'p1', 'p2', 'p2_pck', 'p2_tst', 'p2_mov', 'backend', 'ctrl')
GROUP_RE = re.compile(r'^\s*(\d{4}): (if\(!?p0\) |\(ignorepe\) )?\{(.*)\}((?:\.[a-z]+)*)\s*$')

class Group:
    def __init__(self, idx, guard, body, flags):
        self.idx, self.guard, self.flags, self.text = idx, guard.strip() if guard else '', flags, body
        self.end = '.end' in flags
        b = body.strip()
        self.rpt = 1
        m = re.match(r'repeat (\d+) ,\s*', b)
        if m:
            self.rpt = int(m.group(1))
            b = b[m.end():]
        # the mapping, the phases, the destinations
        pm = re.search(r'(?:^|\s)(%s): ' % '|'.join(PHASES), b)
        head, rest = (b[:pm.start()], b[pm.start():]) if pm else (b, '')
        self.map = {}
        for a in re.finditer(r'\b(i?s\d) = (\S+?)(?:,|$)', head.strip()):
            self.map[a.group(1)] = a.group(2)
        self.ops, self.dests = [], {}
        if rest:
            k = rest.rfind(';')
            tail, opstxt = rest[k + 1:], rest[:k]
            for d in re.finditer(r'(w\d) = (\S+?)(?:,|$)', tail.strip()):
                self.dests[d.group(1)] = d.group(2)
            for o in re.split(r';\s*(?=(?:%s): )' % '|'.join(PHASES), opstxt.strip()):
                mm = re.match(r'(%s): (\S+)\s*(.*)$' % '|'.join(PHASES), o.strip())
                if not mm:
                    raise IRError('op syntax: ' + o)
                name = mm.group(2)
                ctrl_cnd = None
                cm = re.match(r'([a-z0-9_.]+)\(([^)]*)\)$', name)
                if cm:
                    name, ctrl_cnd = cm.group(1), cm.group(2)
                args = [x.strip() for x in mm.group(3).split(',')] if mm.group(3).strip() else []
                self.ops.append((mm.group(1), name, args))

def parse_ir(text):
    """-> the entry function body as a list of nodes: ('block', [Group]), ('if', prologue, then, else),
    ('loop', body) (loop prologue / interlogue / epilogue dropped: Rogue's bookkeeping)"""
    lines = text.splitlines()
    i = 0
    while i < len(lines) and not lines[i].startswith('func '):
        i += 1
    if i == len(lines):
        raise IRError('no function')
    if 'ENTRY' not in lines[i]:
        raise IRError('function type: ' + lines[i])
    i += 2                                     # 'func ...', '{'
    pos = [i]

    def parse_list(stop_on_brace=True):
        nodes, region = [], None
        while pos[0] < len(lines):
            ln = lines[pos[0]]
            s = ln.strip()
            pos[0] += 1
            if not s:
                continue
            if s == '}':
                return nodes, None
            if s.startswith('} else {'):
                return nodes, 'else'
            m = re.match(r'/\* (loop|if) ([LI]\d+) (prologue|interlogue|epilogue) (start|end) \*/', s)
            if m:
                region = m.group(3) if m.group(4) == 'start' else None
                if nodes is not None:
                    nodes.append(('mark', m.group(3), m.group(4)))
                continue
            if s.startswith('block B'):
                nodes.append(('block', []))
                continue
            if re.match(r'loop L\d+ \{', s):
                body, _ = parse_list()
                nodes.append(('loop', body))
                continue
            if re.match(r'if I\d+ \{', s):
                body, how = parse_list()
                els = []
                if how == 'else':
                    els, _ = parse_list()
                nodes.append(('if', body, els))
                continue
            g = GROUP_RE.match(ln)
            if g:
                grp = Group(int(g.group(1)), g.group(2), g.group(3), g.group(4))
                if not nodes or nodes[-1][0] != 'block':
                    nodes.append(('block', []))
                nodes[-1][1].append(grp)
                continue
            raise IRError('line: ' + s)
        return nodes, None

    nodes, _ = parse_list()

    def split_regions(lst):
        """nodes with 'mark's -> {region: [nodes]} ('body' for unmarked)"""
        reg, cur = {'prologue': [], 'interlogue': [], 'epilogue': [], 'body': []}, 'body'
        for n in lst:
            if n[0] == 'mark':
                cur = n[1] if n[2] == 'start' else 'body'
                continue
            reg[cur].append(n)
        return reg

    def norm(lst):
        out = []
        for n in lst:
            if n[0] == 'mark':
                continue
            if n[0] == 'loop':
                r = split_regions(n[1])
                out.append(('loop', norm(r['body'])))
            elif n[0] == 'if':
                r = split_regions(n[1])
                out.append(('if', norm(r['prologue']), norm(r['body']), norm(split_regions(n[2])['body'])))
            else:
                out.append(n)
        return out
    return norm(nodes)

# --- IR execution --------------------------------------------------------------------------------------------------
def fl(x):
    return u2f(x)

class IR:
    def __init__(self, tree, consts, shared, varyings, tile, pixel, imms=(), max_steps=200000):
        self.tree, self.k = tree, consts
        self.sh, self.var, self.tile, self.pixel = shared, varyings, tile, pixel
        self.imms = list(imms)
        self.immmap = align_imms(tree, self.imms)
        self.gi = -1
        self.R = {}
        self.po = {}
        self.p0 = False
        self.kept = True
        self.trace = []        # (group index, register, value)
        self.steps = 0
        self.max_steps = max_steps
        self.notes = set()
        self.uninit = []

    # values
    def reg(self, name):
        m = re.match(r'([a-z_]+?)(\d+)(?:\.\.(\d+))?$', name)
        if not m:
            raise IRError('operand ' + name)
        cls, a = m.group(1), int(m.group(2))
        b = int(m.group(3)) if m.group(3) else a
        out = []
        for k in range(a, b + 1):
            if cls == 'r':
                if k not in self.R:
                    self.uninit.append((self.gi, k))
                out.append(self.R.get(k, 0xbad00000 | (k & 0xff) << 8))
            elif cls == 'sc':
                if k not in self.k:
                    raise IRError('constant register sc%d' % k)
                out.append(self.k[k])
            elif cls == 'sh':
                out.append(self.sh.get(k, 0))
            elif cls == 'po':
                out.append(self.po[k] if k in self.po else (self.tile[k] if k < len(self.tile) else 0))
            elif cls == 'cf':
                out.append(('cf', k))
            elif cls == 'sr' and k in (97, 100):        # PCO_SR_X_P / Y_P: the pixel centre (gl_FragCoord.xy)
                out.append(f2u(self.pixel[k == 100] + 0.5))
            else:
                raise IRError('register class ' + cls)
        return out

    def ival(self, tok):
        """an immediate operand"""
        m = re.match(r'^(-?[0-9.]+(?:e[-+]?\d+)?)f$', tok)
        if m:
            return self.fimm(m.group(1))
        m = re.match(r'^(-?)(nan|inf)f$', tok)
        if m:
            # printed without its bits: a NaN / infinity immediate of the program with that sign, else the default
            sg = 0x80000000 if m.group(1) else 0
            want = [v for v, _ in self.imms if (v & 0x80000000) == sg and (v & 0x7f800000) == 0x7f800000 and
                    bool(v & 0x7fffff) == (m.group(2) == 'nan')]
            return want[0] if want else sg | (0x7fc00000 if m.group(2) == 'nan' else 0x7f800000)
        m = re.match(r'^(0x[0-9a-f]+|-?\d+)u?$', tok)
        if m:
            return int(m.group(1), 0) & M32
        raise IRError('immediate ' + tok)

    def fimm(self, txt):
        """a %f-printed float: the program's immediate that prints the same (aligned in program order, align_imms),
        else the nearest f32"""
        if (self.gi, txt) in self.immmap:
            return self.immmap[(self.gi, txt)]
        cands = [v for v, _ in self.imms if '%f' % u2f(v) == txt]
        if len(set(cands)) == 1:
            return cands[0]
        if len(set(cands)) > 1:
            self.notes.add('ambiguous float immediate %s' % txt)
            return cands[0]
        if txt.lstrip('-') not in ('0.000000',) and '.' in txt and len(txt.split('.')[1]) == 6 and abs(float(txt)) < 1e3:
            self.notes.add('float immediate %s not in the program: nearest f32 used' % txt)
        return f2u(float(txt))

    def mods(self, v, mods, integer=False):
        for md in mods:
            if md == 'flr':
                v = one_src(0x0040, v)
            elif md == 'abs':
                v = (abs(s32(v)) & M32) if integer else v & 0x7fffffff
            elif md == 'neg':
                v = (-v & M32) if integer else v ^ 0x80000000
            elif md in ('e0', 'e1', 'e2', 'e3'):
                raise IRError('element modifier ' + md)
            elif md:
                raise IRError('modifier ' + md)
        return v

    def vec(self, g, tok, integer=False):
        """an operand as a list of values (vectors for ranges)"""
        m = re.match(r'^([a-z_]+\d*(?:\.\.\d+)?)((?:\.[a-z][a-z0-9]*)*)$', tok)
        if m:
            base, mods = m.group(1), [x for x in m.group(2).split('.') if x]
        else:
            base, mods = tok, []
        if base in self.ft:
            v = self.ft[base]
            v = v if isinstance(v, list) else [v]
        elif base in g.map:
            v = self.vec(g, g.map[base], integer)
        elif base == 'fte':
            if 'is0' not in g.map:
                raise IRError('fte without is0')
            v = self.vec(g, g.map['is0'], integer)
        elif re.match(r'(r|sc|sh|po|cf|sr)\d', base):
            v = self.reg(base)
        elif base in ('ft0', 'ft1', 'ft2', 'ft3', 'ft4', 'ft5', 'ftt'):
            raise IRError('%s read before written' % base)
        else:
            v = [self.ival(base)]
        return [self.mods(x, mods, integer) if not isinstance(x, tuple) else x for x in v]

    def val(self, g, tok, integer=False):
        return self.vec(g, tok, integer)[0]

    def write(self, g, dest, values):
        m = re.match(r'([a-z]+)(\d+)(?:\.\.(\d+))?$', dest)
        if not m:
            raise IRError('destination ' + dest)
        cls, a = m.group(1), int(m.group(2))
        b = int(m.group(3)) if m.group(3) else a
        if len(values) < b - a + 1:
            raise IRError('destination %s wider than its value' % dest)
        for k in range(a, b + 1):
            v = values[k - a] & M32
            if cls == 'r':
                self.R[k] = v
                self.trace.append((g.idx, k, v))
            elif cls == 'po':
                self.po[k] = v
            else:
                raise IRError('destination class ' + cls)

    TST = {'z': lambda a, b, T: T(a) == 0, 'nz': lambda a, b, T: T(a) != 0, 'gz': lambda a, b, T: T(a) > 0,
           'gez': lambda a, b, T: T(a) >= 0, 'e': lambda a, b, T: T(a) == T(b), 'ne': lambda a, b, T: T(a) != T(b),
           'l': lambda a, b, T: T(a) < T(b), 'le': lambda a, b, T: T(a) <= T(b), 'g': lambda a, b, T: T(a) > T(b),
           'ge': lambda a, b, T: T(a) >= T(b)}

    def group(self, g):
        self.gi = g.idx
        self.steps += 1
        if self.steps > self.max_steps:
            raise IRError('step limit')
        self.ft = {}
        direct = {}
        last = None
        for ph, name, args in g.ops:
            parts = name.split('.')
            op, fl_ = parts[0], parts[1:]
            if ph == 'ctrl':
                if op in ('wdf', 'nop', 'cndst', 'cndend', 'cndlt', 'cndef', 'br'):
                    continue
                if op == 'cndsm':
                    raise IRError('cndsm outside a loop break')
                raise IRError('ctrl op ' + name)
            fn = getattr(self, 'op_' + op, None)
            if fn is None:
                raise IRError('op ' + name)
            r = fn(g, fl_, args)
            if r is None:
                continue
            dest, v = r
            if dest == 'w0' or dest == 'w1':
                direct[dest] = v
            else:
                self.ft[dest] = v
            last = dest
        if g.ops and all(ph == 'ctrl' for ph, _, _ in g.ops):
            return                       # Rogue's predicate counters (cndst / cndef / cndend ... w0 = the pe register)
        for w, d in g.dests.items():
            src = 'is4' if w == 'w0' else 'is5'
            if w in direct:
                v = direct[w]
            elif src in g.map:
                v = self.vec(g, src)
            elif last is not None and last in self.ft:
                v = self.ft[last]
            else:
                raise IRError('no value for ' + w)
            self.write(g, d, v if isinstance(v, list) else [v])

    # ops: each returns (destination name, value or list)
    def op_mbyp(self, g, f, a):
        v = self.vec(g, a[1])
        return a[0], v[:g.rpt] if g.rpt > 1 else v[0]

    def falu(self, g, f, a, n, fn):
        if g.rpt > 1:
            raise IRError('repeated float op')
        x = [self.val(g, t) for t in a[1:1 + n]]
        r = fn(*x)
        if 'sat' in f:
            r = fsat(r)
        return a[0], r

    def op_fadd(self, g, f, a):
        return self.falu(g, f, a, 2, fop(lambda x, y: x + y))

    def op_fmul(self, g, f, a):
        return self.falu(g, f, a, 2, fop(lambda x, y: x * y))

    def op_fmad(self, g, f, a):
        return self.falu(g, f, a, 3, ffma)

    def op_min(self, g, f, a):
        return self.minmax(g, f, a, False)

    def op_max(self, g, f, a):
        return self.minmax(g, f, a, True)

    def minmax(self, g, f, a, mx):
        x, y = self.val(g, a[1]), self.val(g, a[2])
        T = {'f32': lambda v: fl(ftz(v)), 'u32': lambda v: v, 's32': s32}[f[0]]
        return a[0], (x if (T(x) >= T(y) if mx else T(x) <= T(y)) else y)

    def one(self, g, a, code):
        return a[0], one_src(code, self.val(g, a[1]))

    def op_frcp(self, g, f, a):
        return self.one(g, a, 0x0080)

    def op_frsq(self, g, f, a):
        return self.one(g, a, 0x0081)

    def op_flog(self, g, f, a):
        return self.one(g, a, 0x0084)

    def op_fexp(self, g, f, a):
        return self.one(g, a, 0x0085)

    def op_tst(self, g, f, a):
        typ, cond = f[0], f[1]
        T = {'f32': lambda v: fl(ftz(v)), 'u32': lambda v: v, 's32': s32}.get(typ)
        if T is None or cond not in self.TST:
            raise IRError('tst.' + '.'.join(f))
        x = self.val(g, a[2], typ != 'f32')
        y = self.val(g, a[3], typ != 'f32') if a[3] != '_' else 0
        r = bool(self.TST[cond](x, y, T))
        if a[1] == 'p0':
            self.p0 = r
        elif a[1] != '_':
            raise IRError('tst predicate ' + a[1])
        return a[0], int(r)

    def op_movc(self, g, f, a):
        c = self.val(g, a[2])
        if f or a[1] != '_' or any(x != '_' for x in a[5:]):
            raise IRError('movc form')
        return a[0], self.val(g, a[3]) if c else self.val(g, a[4])

    def op_pck(self, g, f, a):
        fm = [x for x in f if x not in ('roundzero',)]
        if fm == ['zero']:
            return a[0], 0
        if fm == ['one']:
            return a[0], 0x3f800000
        if fm == ['f16f16']:
            v = self.vec(g, a[1])
            if g.rpt != 2 or len(v) < 2:
                raise IRError('pck.f16f16 without a pair')
            return a[0], f2h_bits(fl(ftz(v[0]))) | f2h_bits(fl(ftz(v[1]))) << 16
        if fm in (['u32'], ['s32']):
            if g.rpt != 1:
                raise IRError('repeated pck')
            x = self.val(g, a[1])
            if 'roundzero' not in f:
                x = f2u(round_even(fl(ftz(x))))      # Rogue's default rounding: to nearest even
            return a[0], f2int(x, fm == ['s32'])
        raise IRError('pck.' + '.'.join(f))

    def op_unpck(self, g, f, a):
        if f == ['f16f16']:
            x = self.val(g, a[1])
            v = [ftz(f2u(h2f_bits(x))), ftz(f2u(h2f_bits(x >> 16)))]
            return a[0], v[:g.rpt] if g.rpt > 1 else v[0]
        if f in (['u32'], ['s32']) and g.rpt == 1:
            x = self.val(g, a[1], True)
            return a[0], f2u(float(x if f == ['u32'] else s32(x)))
        raise IRError('unpck.' + '.'.join(f))

    def op_bbyp0bm_imm32(self, g, f, a):
        return a[0], self.ival(a[3])

    def op_bbyp0bm(self, g, f, a):
        self.ft['ft4'] = self.val(g, a[3], True)        # the bitwise pipeline's input: s1 (pco_map.py)
        return None

    def op_bbyp0s1(self, g, f, a):
        return a[0], self.val(g, a[2], True)

    def op_shift(self, g, f, a):
        v = self.val(g, a[1], True)
        k = self.val(g, a[2], True) & 31
        if f[0] == 'shr':
            r = v >> k
        elif f[0] == 'lsl':
            r = (v << k) & M32
        elif f[0].startswith('asr'):
            r = (s32(v) >> k) & M32
        else:
            raise IRError('shift.' + '.'.join(f))
        return a[0], r

    def op_logical(self, g, f, a):
        x, y = self.val(g, a[2], True), self.val(g, a[4], True)
        r = {'and': x & y, 'or': x | y, 'xor': x ^ y, 'xnor': ~(x ^ y) & M32, 'nand': ~(x & y) & M32,
             'nor': ~(x | y) & M32}.get(f[0])
        if r is None:
            raise IRError('logical.' + f[0])
        return a[0], r

    def op_imadd32(self, g, f, a):
        if a[4] != '_':
            raise IRError('imadd32 carry-in')
        x, y, z = (self.val(g, t, True) for t in a[1:4])
        return a[0], (x * y + z) & M32

    def op_iadd32(self, g, f, a):
        x, y = self.val(g, a[1], True), self.val(g, a[2], True)
        return a[0], (x + y) & M32

    def op_add64_32(self, g, f, a):
        """(hi:lo) + x, x sign-extended with .s. The encoder adds no carry (pco_apple.c PCO_OP_ADD64_32: "the user GPU
        range never carries for buffer offsets"); the IR follows that assumption and notes where it changed a result"""
        lo, hi, x = (self.val(g, t, True) for t in a[2:5])
        if a[5] != '_':
            raise IRError('add64_32 carry-in')
        full = ((hi << 32 | lo) + (x - (1 << 32) if 's' in f and x & 0x80000000 else x)) & 0xffffffffffffffff
        if full >> 32 != hi:
            self.notes.add('add64_32: a carry / sign extension the encoder does not make (ignored on both sides)')
        self.ft[a[1]] = hi
        return a[0], (lo + x) & M32

    def op_ld(self, g, f, a):
        """ld dest, drc, count, address pair: word i from mem_stub(address + 4 i) (no carry, as the encoder)"""
        n = self.ival(a[2])
        ad = self.vec(g, a[3], True)
        if len(ad) < 2:
            raise IRError('ld address')
        self.notes.add('memory loads stubbed (mem_stub of the address)')
        vals = [a8emu.mem_stub(((ad[0] + 4 * i) & M32) | ad[1] << 32) for i in range(n)]
        self.write(g, g.map[a[0]], vals)
        return None

    def op_movwm(self, g, f, a):
        if a[0] != 'w0':
            raise IRError('movwm form')
        return 'w0', self.val(g, a[1])

    def op_fitrp(self, g, f, a):
        return self.itr(g, f, a, a[-1])

    def op_fitr(self, g, f, a):
        return self.itr(g, f, a, a[-1])

    def itr(self, g, f, a, cnt):
        n = self.ival(cnt)
        cf = self.vec(g, a[2])
        if not cf or not isinstance(cf[0], tuple):
            raise IRError('fitr coefficients')
        base = cf[0][1]
        vals = [self.var.get(base + 4 * k, 0) for k in range(n)]
        self.write(g, g.map[a[0]], vals)
        return None

    def op_smp(self, g, f, a):
        # smp dest, drc, tex (s0), coords (s1), sampler (s2), lod / extra (s3), channels
        if any(x in f for x in ('proj', 'integer', 'f16')):
            raise IRError('smp.' + '.'.join(f))
        if 'nncoords' in f:
            self.notes.add('smp.nncoords (texel coordinates): the A8 fragment form carries no such bit (stub ignores it)')
        tex = g.map.get(a[2], a[2])
        smp = g.map.get(a[4], a[4])
        mt, ms = re.match(r'sh(\d+)', tex), re.match(r'sh(\d+)', smp)
        if not mt or not ms:
            raise IRError('smp state not in shared registers')
        c = self.vec(g, a[3])
        n = self.ival(a[6])
        vals = [a8emu.smp_stub(int(mt.group(1)), int(ms.group(1)), c[0], c[1], k) for k in range(4)][:n]
        self.notes.add('samples stubbed (smp_stub of texture / sampler base and u, v)')
        self.write(g, g.map[a[0]], vals)
        return None

    def op_fdsx(self, g, f, a):
        return a[0], a8emu.deriv_stub(self.val(g, a[1]), False)

    def op_fdsxf(self, g, f, a):
        return self.op_fdsx(g, f, a)

    def op_fdsy(self, g, f, a):
        return a[0], a8emu.deriv_stub(self.val(g, a[1]), True)

    def op_fdsyf(self, g, f, a):
        return self.op_fdsy(g, f, a)

    def op_alphaf(self, g, f, a):
        self.alphaf_seen = True
        return None

    def op_wdf(self, g, f, a):
        return None

    def op_nop(self, g, f, a):
        return None

    # control flow
    def run_list(self, nodes, guarded=True):
        for n in nodes:
            if n[0] == 'block':
                for g in n[1]:
                    if guarded and g.guard in ('if(p0)', 'if(!p0)'):
                        want = g.guard == 'if(p0)'
                        is_alphaf = any(op[1] == 'alphaf' for op in g.ops)
                        if is_alphaf:
                            # pco's discard: tst.u32.z p0 = (cond == 0); if (p0) alphaf: the pixel stays where p0
                            self.kept = self.p0 == want
                            continue
                        if self.p0 != want:
                            continue
                    elif any(op[1] == 'alphaf' for op in g.ops):
                        continue                 # unpredicated: every pixel stays
                    self.group(g)
            elif n[0] == 'if':
                self.run_list(n[1], guarded)
                taken = not self.p0              # the then-lanes: cond != 0 (pco_apple.c if_cond_reg)
                brk = self.is_break(n)
                if brk:
                    if taken:
                        raise Break()
                    continue
                self.run_list(n[2] if taken else n[3], False)
            elif n[0] == 'loop':
                k = 0
                try:
                    while True:
                        self.run_list(n[1], guarded)
                        k += 1
                        if k > 100000:
                            raise IRError('loop limit')
                except Break:
                    pass
            else:
                raise IRError('node ' + n[0])

    def is_break(self, n):
        ops = [op[1].split('.')[0] for b in n[2] if b[0] == 'block' for g in b[1] for op in g.ops]
        if 'cndsm' in ops:
            if any(o not in ('cndsm', 'nop') for o in ops) or n[3] or any(b[0] != 'block' for b in n[2]):
                raise IRError('cndsm with other work (not a plain break)')
            return True
        return False

    def run(self):
        try:
            self.run_list(self.tree)
        except Break:
            raise IRError('break outside a loop')
        return self

class Break(Exception):
    pass

def round_even(x):
    if x != x or x in (float('inf'), float('-inf')):
        return x
    return float(round(x))          # Python rounds halves to even

def tree_groups(nodes):
    for n in nodes:
        if n[0] == 'block':
            yield from n[1]
        elif n[0] == 'if':
            yield from tree_groups(n[1])
            yield from tree_groups(n[2])
            yield from tree_groups(n[3])
        elif n[0] == 'loop':
            yield from tree_groups(n[1])

def align_imms(tree, imms):
    """(group, printed float) -> the A8 immediate. The IR's float immediates (bbyp0bm_imm32 w0 = r<k>) in group
    order are matched to the program's move immediates in program order (the encoder keeps the order), each to the
    next one that prints the same and, where the temporaries' base (A8 register of r0) is known, writes register
    base + k: "0.000000f" is both 0 and 1e-20"""
    groups = sorted(tree_groups(tree), key=lambda g: g.idx)
    want = []
    for g in groups:
        for _, name, args in g.ops:
            for t in args:
                m = re.match(r'^(-?[0-9.]+)f$', t)
                if m:
                    d = re.match(r'r(\d+)$', g.dests.get('w0', '')) if name == 'bbyp0bm_imm32' else None
                    want.append((g.idx, m.group(1), int(d.group(1)) if d else None))
    import collections
    base = collections.Counter()
    for gi, txt, k in want:
        if k is None or txt.lstrip('-') == '0.000000':
            continue
        for v, d in imms:
            if d is not None and '%f' % u2f(v) == txt and 0 <= d - k <= 8:
                base[d - k] += 1
    for g in groups:                     # exact (integer / hex) immediates anchor the base too
        for _, name, args in g.ops:
            if name != 'bbyp0bm_imm32' or len(args) < 4:
                continue
            m, d = re.match(r'^(0x[0-9a-f]+|\d+)u?$', args[3]), re.match(r'r(\d+)$', g.dests.get('w0', ''))
            if m and d:
                for v, dd in imms:
                    if dd is not None and v == int(m.group(1), 0) and 0 <= dd - int(d.group(1)) <= 8:
                        base[dd - int(d.group(1))] += 1
    nv = base.most_common(1)[0][0] if base else None
    out, pos = {}, 0
    for gi, txt, k in want:
        for j in range(pos, len(imms)):
            v, d = imms[j]
            if v & 0x7f800000 == 0 and v & 0x7fffffff:
                continue                 # denormals: integer constants of other groups (a float immediate never is)
            if '%f' % u2f(v) == txt and (k is None or d is None or
                                         (d == nv + k or nv + k > 31 if nv is not None else 0 <= d - k <= 8)):
                out[(gi, txt)] = v
                pos = j + 1
                if nv is None and k is not None and d is not None:
                    nv = d - k           # the first placed immediate fixes the base
                break
    return out

# --- comparison ----------------------------------------------------------------------------------------------------
def program_imms(code):
    """[(value, destination register or None)] of an A8 program's immediates (move immediates, literals), in
    program order: to resolve %f-printed IR floats"""
    out = []
    for _, ws in seg.split(code):
        if (ws[0] & 0xdfff) in (0x0198, 0x0199) and len(ws) in (6, 7) and ws[2] & 1 and ws[3] & 0x20:
            if (ws[0] & 0xdfff) == 0x0198 and ws[-2:] == [0x0154, 0x0038]:
                out.append((a8emu.imm_split(ws), (ws[1] & 0xff) >> 1))
            elif ws[-1] == 0x0070 and not (ws[-2] & 0x0e00):
                out.append((a8emu.imm_split(ws), None))
    return out

def inputs(seed):
    rnd = random.Random(seed)
    kind = seed % 3
    def val():
        if kind == 0:
            return f2u(rnd.choice([rnd.uniform(-2, 2), rnd.uniform(0, 1), float(rnd.randint(-3, 3))]))
        if kind == 1:
            return rnd.randint(0, 7)
        return rnd.getrandbits(32) if rnd.random() < 0.5 else f2u(rnd.uniform(-8, 8))
    sh = {k: val() for k in range(256)}
    var = {c: val() for c in range(0, 260, 4)}
    tile = [rnd.getrandbits(32) for _ in range(4)]
    return sh, var, tile

def f16_close(a, b):
    """both halves equal or one f16 ulp apart, as normal f16 values (integers in an f16-looking pair are not close)"""
    for sh in (0, 16):
        x, y = (a >> sh) & 0xffff, (b >> sh) & 0xffff
        if x == y:
            continue
        if (x ^ y) & 0x8000 or abs(x - y) > 1 or not (x >> 10) & 0x1f or not (y >> 10) & 0x1f:
            return False
    return True

def f32_close(a, b, ulps=4):
    """a few f32 ulps apart, as normal floats (small integers are denormals: never close)"""
    if (a ^ b) & 0x80000000 or not (a >> 23) & 0xff or not (b >> 23) & 0xff:
        return False
    return abs((a & 0x7fffffff) - (b & 0x7fffffff)) <= ulps

def localise(ir, emu):
    """the first IR register write whose value the A8 program never produced in the matching register (pco temp k is
    A8 register nvtx + k; nvtx picked as the best match among 0..8)"""
    hb = home_base()
    best = None
    for nv in range(0, 9):
        a8 = {}
        for off, r, v in emu.trace:
            a8.setdefault(r, []).append((off, v))
        ok, first = 0, None
        for gi, k, v in ir.trace:
            if k >= hb:
                continue
            hw = nv + k
            if hw > 31:
                continue
            if any(x == v for _, x in a8.get(hw, [])):
                ok += 1
            elif first is None:
                first = (gi, k, v, hw, a8.get(hw, []))
        if best is None or ok > best[0]:
            best = (ok, nv, first)
    return best

def disasm_at(code, off):
    for o, ws in seg.split(code):
        if o == off:
            return a8isa.fmt_one(ws)
    return '?'

def compare_one(case, irtext, code, seeds, consts):
    tree = parse_ir(irtext)
    imms = program_imms(code)
    res = []
    for sd in seeds:
        sh, var, tile = inputs(sd)
        ir = IR(tree, consts, sh, var, tile, (3, 5), imms, max_steps=200000)
        try:
            ir.run()
        except IRError as e:
            if 'limit' in str(e):
                res.append(('inconclusive', sd, 'IR: ' + str(e)))
                continue
            return [('ir-unsupported', sd, str(e))]
        emu = a8emu.FragEmu(code, sh, var, tile, (3, 5), max_steps=400000)
        try:
            emu.run()
        except Unsupported as e:
            if 'step limit' in str(e):
                return [('a8-hang', sd, str(e))]
            return [('a8-unsupported', sd, str(e))]
        bad, ulp = [], []
        if not ir.po and 'po' in irtext.split('shader ir after passes:')[-1]:
            return [('ir-unsupported', sd, 'the IR run wrote no pixel output (listing cut or unparsed)')]
        for k in sorted(ir.po):
            want = ir.po[k]
            got = emu.outputs[k] if k < len(emu.outputs) else None
            if got == want:
                continue
            if got is not None and (f16_close(got, want) or f32_close(got, want)):
                ulp.append((k, want, got))
            else:
                bad.append((k, want, got))
        if ir.kept != emu.kept:
            bad.append(('discard', 'kept' if ir.kept else 'discarded', 'kept' if emu.kept else 'discarded'))
        if bad:
            # an output that differs only through an ulp-level difference upstream (fmad fused here, fmul + fadd in
            # the encoder's fallback) amplified by a stub or a compare: classified 'ulp', with the place
            loc = localise(ir, emu)
            near = loc and loc[2] and any(f32_close(x, loc[2][2]) for _, x in loc[2][4])
            nan = any((v & 0x7f800000) == 0x7f800000 and v & 0x7fffff for _, _, v in ir.trace)
            res.append(('ulp' if near else 'mismatch-nan' if nan else 'mismatch', sd, bad, ir, emu))
        elif ulp:
            res.append(('ulp', sd, ulp, ir, emu))
        else:
            res.append(('ok', sd, ir, emu))
    return res

def run(out, verbose=False, case_filter=None, nseeds=6):
    consts = const_table()
    ps = pairs(os.path.join(out, 'ir.log'))
    dump = set()
    cj = os.path.join(out, 'code.jsonl')
    if os.path.exists(cj):
        for l in open(cj):
            try:
                dump.add(json.loads(l)['usc'])
            except ValueError:
                pass
    stats = {}
    seen = {}
    lines = []
    import collections
    why = collections.Counter()
    for case, irtext, code in ps:
        if case_filter and case_filter not in case:
            continue
        if not code:
            stats['refused by the encoder (no binary)'] = stats.get('refused by the encoder (no binary)', 0) + 1
            continue
        key = (irtext.split('shader ir after passes:')[-1], code)
        if key in seen:
            stats['duplicate (same IR and binary)'] = stats.get('duplicate (same IR and binary)', 0) + 1
            continue
        if dump and code.hex() not in dump:
            # the printed binary must be one G4P_CODEDUMP wrote (a broken pairing would compare unrelated programs)
            stats['binary not in the code dump (pairing unsure)'] = stats.get('binary not in the code dump (pairing unsure)', 0) + 1
            continue
        try:
            r = compare_one(case, irtext, code, list(range(nseeds)), consts)
        except IRError as e:
            r = [('ir-unsupported', 0, str(e))]
        seen[key] = r
        kinds = [x[0] for x in r]
        mseeds = [x[1] for x in r if x[0] in ('mismatch', 'ulp')]
        if 'mismatch' not in kinds and 'mismatch-nan' in kinds:
            # every differing seed had a NaN in the IR's values: NaN compares (pco_apple.c writes a >= b as !(b > a),
            # true for NaN where the IR's test is false) and NaN propagation decide there; GLSL leaves NaN undefined
            cls = 'mismatch with NaN values only (low confidence)'
        elif 'mismatch' in kinds and all(sd % 3 == 1 for sd in mseeds):
            # only with the small-integer inputs, which read as float denormals: flush-to-zero ties (max of two
            # denormals, compares of flushed values) decide there, where the hardware's behaviour is not known
            cls = 'mismatch with denormal inputs only (low confidence)'
        elif 'mismatch' in kinds:
            cls = 'mismatch'
        elif kinds and kinds[0] in ('ir-unsupported', 'a8-unsupported', 'a8-hang'):
            cls = kinds[0]
            why[(cls, re.sub(r'r\d+', 'rN', r[0][2])[:100])] += 1
        elif 'ulp' in kinds:
            cls = 'ulp only'
        elif all(k == 'inconclusive' for k in kinds):
            cls = 'inconclusive (loop limit on every input)'
        else:
            cls = 'match'
        stats[cls] = stats.get(cls, 0) + 1
        if cls.startswith('mismatch') or (verbose and cls != 'match'):
            lines.append(report(case, irtext, code, r))
    total = sum(v for k, v in stats.items() if k not in ('duplicate (same IR and binary)',))
    print('fragment listings %d (%d distinct (IR, binary) pairs compared, seeds per program %d)' %
          (len(ps), len(seen), nseeds))
    for k, v in sorted(stats.items(), key=lambda kv: -kv[1]):
        print('  %5d  %s' % (v, k))
    full = sum(v for k, v in stats.items() if k in ('match', 'ulp only') or k.startswith('mismatch'))
    print('fully emulated on both sides: %d of %d distinct encoded programs (%.1f%%)' %
          (full, len(seen), 100.0 * full / max(len(seen), 1)))
    if why:
        print('not run (reason, count):')
        for (c, w), n in why.most_common(30):
            print('  %4d  %s: %s' % (n, c, w))
    for l in lines:
        print(l)

def report(case, irtext, code, r):
    out = ['', '== %s' % case]
    order = {'mismatch': 0, 'mismatch-nan': 1}
    for x in sorted(r, key=lambda x: (order.get(x[0], 2), x[1] % 3 == 1)):
        if x[0] in ('mismatch', 'mismatch-nan'):
            _, sd, bad, ir, emu = x
            out.append('  seed %d: ' % sd + '; '.join(
                '%s: IR %s A8 %s' % ('po%d' % k if isinstance(k, int) else k,
                                     '%08x' % w if isinstance(w, int) else w,
                                     '%08x' % g if isinstance(g, int) else g) for k, w, g in bad))
            loc = localise(ir, emu)
            if loc and loc[2]:
                gi, k, v, hw, writes = loc[2]
                gtxt = [l.strip() for l in irtext.splitlines() if re.match(r'\s*%04d: ' % gi, l)]
                out.append('    first IR value the A8 program never made (temps at r%d+): group %04d r%d = %08x '
                           '(A8 r%d)' % (loc[1], gi, k, v, hw))
                out.append('      IR  ' + (gtxt[0][:200] if gtxt else '?'))
                for off, val in writes[:4]:
                    out.append('      A8  r%d = %08x at %04x  %s' % (hw, val, off, disasm_at(code, off)))
            if emu.uninit:
                out.append('    A8 reads of registers nothing wrote: ' +
                           ', '.join('r%d at %04x' % (rr, o) for o, rr in emu.uninit[:6]))
            break
        elif x[0] in ('ir-unsupported', 'a8-unsupported', 'a8-hang'):
            out.append('  %s: %s' % (x[0], x[2]))
            break
        elif x[0] == 'ulp':
            out.append('  seed %d ulp: ' % x[1] + ', '.join('%s IR %s A8 %s' % t for t in x[2]))
    return '\n'.join(out)

def check_pcosim(out):
    """tools/gl/pcosim.py and IR on the same straight-line listings (inputs u, v = 0.3, 0.7, no shared registers)"""
    sys.path.insert(0, os.path.join(TOP, 'linux-on-iphone6', 'tools', 'gl'))
    import importlib
    saved = sys.argv
    sys.argv = ['pcosim', '', CONSTS]
    pcosim = importlib.import_module('pcosim')
    sys.argv = saved
    consts = const_table()
    n = same = differ = 0
    seen = set()
    for case, irtext, code in pairs(os.path.join(out, 'ir.log')):
        body = irtext.split('shader ir after passes:')[-1]
        if body in seen or 'loop L' in body or 'if I' in body:
            continue
        seen.add(body)
        lines = body.splitlines()
        try:
            _, po = pcosim.run(lines, [0.3, 0.7], {})
        except Exception:
            continue
        try:
            ir = IR(parse_ir(irtext), consts, {}, {4: f2u(0.3), 8: f2u(0.7)}, [], (3, 5), program_imms(code or b''))
            ir.run()
        except (IRError, Exception):
            continue
        n += 1
        if all(ir.po.get(k) == v for k, v in po.items()) and po:
            same += 1
        else:
            differ += 1
            if differ <= 5:
                print('differ:', case, {k: '%08x' % v for k, v in po.items()},
                      {k: '%08x' % v for k, v in ir.po.items()})
    print('pcosim vs IR: %d listings both ran, %d same outputs, %d differ' % (n, same, differ))

def mutate(out, seed=1):
    """the harness's sensitivity: per distinct program one random change (an ALU source register, an ALU op, a move
    source, a select's compare code, an immediate bit); of the changes that alter the A8 program's own outputs (others
    are dead code), how many a8diff reports"""
    import collections
    rnd = random.Random(seed)
    consts = const_table()
    det, tot, dead = collections.Counter(), collections.Counter(), collections.Counter()
    seen = set()
    for case, irt, code in pairs(os.path.join(out, 'ir.log')):
        if not code or code in seen:
            continue
        seen.add(code)
        ins = seg.split(code)
        cand = []
        for i, (off, ws) in enumerate(ins):
            if ws[0] == 0x0199 and len(ws) == 4:
                cand += [('alu2 source', i), ('alu2 op', i)]
            if ws[0] == 0x0198 and len(ws) == 5 and ws[3] == 0x0154:
                cand.append(('move source', i))
            if ws[0] == 0x019a and len(ws) == 5 and ws[4] & 0xff00 == 0x6000:
                cand.append(('select code', i))
            if ws[0] & 0xdfff == 0x0198 and len(ws) in (6, 7) and ws[2] & 1 and ws[3] & 0x20:
                cand.append(('immediate bit 14', i))
        if not cand:
            continue
        k, i = rnd.choice(cand)
        off, ws = ins[i]
        w = list(ws)
        if k in ('alu2 source', 'move source'):
            w[2] ^= 0x0004
        elif k == 'alu2 op':
            w[3] = {0x0044: 0x0048, 0x0048: 0x0044, 0x00a1: 0x00c6, 0x00c6: 0x00a1, 0x00c8: 0x00ce, 0x00ce: 0x00c8,
                    0x00a2: 0x00a1}.get(w[3], w[3] ^ 1)
        elif k == 'select code':
            w[4] = 0x6000 | {0x59: 0x5d, 0x5d: 0x59, 0x55: 0x59, 0xb6: 0xbe, 0xbe: 0xb6}[w[4] & 0xff]
        else:
            w[3] ^= 0x0040
        b = bytearray(code)
        b[off:off + 2 * len(w)] = struct.pack('<%dH' % len(w), *w)
        live = False
        for sd in range(6):
            sh, var, tile = inputs(sd)
            try:
                e1 = a8emu.FragEmu(code, sh, var, tile).run()
                e2 = a8emu.FragEmu(bytes(b), sh, var, tile, max_steps=50000).run()
                live |= e1.outputs != e2.outputs or e1.kept != e2.kept
            except Unsupported:
                live = True
        if not live:
            dead[k] += 1
            continue
        tot[k] += 1
        try:
            r = compare_one(case, irt, bytes(b), list(range(6)), consts)
        except IRError:
            continue
        det[k] += any(x[0] in ('mismatch', 'mismatch-nan', 'a8-unsupported', 'a8-hang') for x in r)
    for k in sorted(tot):
        print('%-17s reported %3d of %3d live changes (%d dead / equivalent)' % (k, det[k], tot[k], dead[k]))
    print('total: %d of %d' % (sum(det.values()), sum(tot.values())))

def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__ or open(__file__).read().split('\nimport')[0])
        return
    if a[0] == 'collect':
        collect(a[1], a[2], a[3] if len(a) > 3 else 'gles3')
    elif a[0] == 'run':
        cf = a[a.index('--case') + 1] if '--case' in a else None
        ns = int(a[a.index('--seeds') + 1]) if '--seeds' in a else 6
        run(a[1], '-v' in a, cf, ns)
    elif a[0] == 'mutate':
        mutate(a[1], int(a[2]) if len(a) > 2 else 1)
    elif a[0] == 'check-pcosim':
        check_pcosim(a[1])
    else:
        print('usage: a8diff.py collect LIST OUT [MODULE] | run OUT [-v] [--case S] [--seeds N] | check-pcosim OUT')

if __name__ == '__main__':
    main()
