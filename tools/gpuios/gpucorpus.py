# gpucorpus.py - case lists for gpusession.py (re/GPU-SESSIONS.md): compute variants, render passes, textures and
# the USC ISA corpus. Only our own Metal sources and test inputs; the captured binaries go to var/ (gitignored).
import math, struct

f4 = lambda *v: struct.pack('<%df' % len(v), *v).hex()
def u32s(vals):
    return struct.pack('<%dI' % len(vals), *[v & 0xffffffff for v in vals]).hex()

# ---------------- compute variants (R1 / dispatch ABI) ----------------
STORE = 'kernel void k(device uint *o [[buffer(0)]]) { o[0] = 0x%xu; }'
def store_spec(c):
    return {'src': STORE % c, 'bufs': [{'len': 64}], 'passes': [[{'fn': 'k', 'grid': [1, 1, 1], 'tg': [1, 1, 1]}]]}

def compute_cases():
    one = lambda fn='k', grid=(1, 1, 1), tg=(1, 1, 1): {'fn': fn, 'grid': list(grid), 'tg': list(tg)}
    c = []
    c.append(('store1234', store_spec(0x1234)))
    c.append(('store1234-again', store_spec(0x1234)))	# same pipeline, new buffer: per-dispatch data only
    c.append(('store5678', store_spec(0x5678)))
    c.append(('copy', {'src': 'kernel void k(device const uint *a [[buffer(0)]], device uint *o [[buffer(1)]]) { o[0] = a[0] + 1; }',
                       'bufs': [{'len': 64, 'init': u32s([0x1000] * 16)}, {'len': 64}], 'passes': [[one()]]}))
    c.append(('grid64', {'src': 'kernel void k(device uint *o [[buffer(0)]], uint i [[thread_position_in_grid]]) { o[i] = i * 3 + 1; }',
                         'bufs': [{'len': 256}], 'passes': [[one(grid=(4, 1, 1), tg=(16, 1, 1))]]}))
    c.append(('ids2d', {'src': '''kernel void k(device uint *o [[buffer(0)]], uint2 g [[thread_position_in_grid]],
        uint2 tg [[threadgroup_position_in_grid]], uint2 l [[thread_position_in_threadgroup]], uint li [[thread_index_in_threadgroup]],
        uint2 tpg [[threads_per_threadgroup]]) { o[g.y * 8 + g.x] = g.x | g.y << 4 | tg.x << 8 | tg.y << 12 | l.x << 16 | l.y << 20 | li << 24 | tpg.x << 28; }''',
                        'bufs': [{'len': 256}], 'passes': [[one(grid=(2, 2, 1), tg=(4, 4, 1))]]}))
    c.append(('setbytes', {'src': 'kernel void k(device uint *o [[buffer(0)]], constant uint4 &c [[buffer(1)]]) { o[0] = c.x + c.w; }',
                           'bufs': [{'len': 64}], 'bytes': [{'idx': 1, 'data': u32s([0x11110000, 2, 3, 0x2222])}], 'passes': [[one()]]}))
    c.append(('tgmem', {'src': '''kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]],
        uint l [[thread_index_in_threadgroup]], uint g [[thread_position_in_grid]]) { t[l] = l * 7; threadgroup_barrier(mem_flags::mem_threadgroup); o[g] = t[15 - l]; }''',
                        'bufs': [{'len': 128}], 'tgmem': [{'idx': 0, 'len': 64}], 'passes': [[one(grid=(2, 1, 1), tg=(16, 1, 1))]]}))
    c.append(('atomic', {'src': 'kernel void k(device atomic_uint *o [[buffer(0)]], uint i [[thread_position_in_grid]]) { atomic_fetch_add_explicit(&o[0], i + 1, memory_order_relaxed); }',
                         'bufs': [{'len': 64}], 'passes': [[one(grid=(4, 1, 1), tg=(16, 1, 1))]]}))
    two = 'kernel void k(device uint *o [[buffer(0)]]) { o[0] = 0x1111u; }\nkernel void k2(device uint *o [[buffer(0)]]) { o[1] = 0x2222u; }\nkernel void k3(device uint *o [[buffer(0)]]) { o[2] = o[0] + o[1]; }'
    c.append(('three-dispatches', {'src': two, 'bufs': [{'len': 64}], 'passes': [[one('k'), one('k2'), one('k3')]]}))
    c.append(('two-encoders', {'src': two, 'bufs': [{'len': 64}], 'passes': [[one('k'), one('k2')], [one('k3')]]}))
    c.append(('texwrite', {'src': 'kernel void k(texture2d<float, access::write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) { t.write(float4(g.x / 15.0, g.y / 15.0, 0.5, 1.0), g); }',
                           'textures': [{'idx': 0, 'fmt': 70, 'w': 16, 'h': 16, 'usage': 3}], 'passes': [[one(grid=(4, 4, 1), tg=(4, 4, 1))]]}))
    pat = u32s([0xa5000000 | y << 8 | x for y in range(16) for x in range(16)])
    c.append(('texread', {'src': 'kernel void k(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], device float4 *o [[buffer(0)]], uint2 g [[thread_position_in_grid]]) { o[g.y * 4 + g.x] = t.sample(s, (float2(g) + 0.5) / 4.0); o[16 + g.y * 4 + g.x] = t.read(g * 3); }',
                          'bufs': [{'len': 512}], 'textures': [{'idx': 0, 'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'init': pat}],
                          'samplers': [{'idx': 0}], 'passes': [[one(grid=(1, 1, 1), tg=(4, 4, 1))]]}))
    c.append(('bigdispatch', {'src': 'kernel void k(device uint *o [[buffer(0)]], uint i [[thread_position_in_grid]]) { o[i] = i; }',
                              'bufs': [{'len': 4096 * 4}], 'passes': [[one(grid=(64, 1, 1), tg=(64, 1, 1))]]}))
    return c

# ---------------- render passes (R3) ----------------
RSRC = '''
struct VO { float4 pos [[position]]; float4 col; float2 uv; };
vertex VO vs(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) {
    VO o; o.pos = v[vid]; o.col = float4(vid == 0, vid == 1, vid == 2, 1); o.uv = v[vid].xy * 0.5 + 0.5; return o; }
vertex VO vs_inst(uint vid [[vertex_id]], uint iid [[instance_id]], constant float4 *v [[buffer(0)]]) {
    VO o; float2 off = float2(iid % 10, iid / 10) * 0.18 - 0.85; o.pos = float4(v[vid].xy * 0.08 + off, 0, 1);
    o.col = float4((iid & 1), (iid >> 1) & 1, (iid >> 2) & 1, 1); o.uv = 0; return o; }
fragment float4 fs_solid(constant float4 &c [[buffer(0)]]) { return c; }
fragment float4 fs_col(VO in [[stage_in]]) { return in.col; }
fragment float4 fs_tex(VO in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }
fragment uint fs_upos(VO in [[stage_in]]) { return uint(in.pos.x) | uint(in.pos.y) << 12 | 0x5a000000u; }
struct MRT { float4 a [[color(0)]]; float4 b [[color(1)]]; };
fragment MRT fs_mrt(VO in [[stage_in]]) { MRT m; m.a = in.col; m.b = float4(1) - in.col; return m; }
'''
TRI = f4(-0.5, -0.5, 0, 1, 0.5, -0.5, 0, 1, 0, 0.5, 0, 1)
TRI2 = f4(-0.9, -0.2, 0, 1, 0.1, -0.9, 0, 1, 0.4, 0.8, 0, 1)
QUAD = f4(-1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, -1, 0, 1, 1, 1, 0, 1, -1, 1, 0, 1)
NEAR = f4(-0.6, -0.6, 0.2, 1, 0.6, -0.6, 0.2, 1, 0, 0.6, 0.2, 1)
FAR = f4(-1, -1, 0.8, 1, 1, -1, 0.8, 1, 0, 1, 0.8, 1)

def render_cases():
    base = lambda **k: dict({'src': RSRC, 'vs': 'vs', 'fs': 'fs_solid', 'w': 64, 'h': 64,
                             'colors': [{'fmt': 80, 'clear': [0.25, 0.5, 0.75, 1.0]}], 'draws': []}, **k)
    tri = lambda verts=TRI, col=(1, 0, 0, 1): {'verts': verts, 'count': 3, 'fbytes': f4(*col)}
    pat = u32s([0xff000000 | (y * 16) << 8 | x * 16 for y in range(16) for x in range(16)])
    return [
        ('clear', base()),
        ('clear2', base(colors=[{'fmt': 80, 'clear': [0.125, 0.0, 1.0, 0.5]}])),
        ('tri', base(draws=[tri()])),
        ('tri-moved', base(draws=[tri(TRI2, (0, 1, 0, 1))])),
        ('tri-two-draws', base(draws=[tri(), tri(TRI2, (0, 0, 1, 1))])),
        ('varying', base(fs='fs_col', draws=[{'verts': TRI, 'count': 3}])),
        ('texture', base(fs='fs_tex', draws=[{'verts': QUAD, 'count': 6}],
                         textures=[{'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'init': pat}])),
        ('depth', base(depth=True, draws=[tri(FAR, (0, 0, 1, 1)), tri(NEAR, (1, 1, 0, 1))])),
        ('msaa4', base(samples=4, draws=[tri()])),
        ('mrt', base(fs='fs_mrt', colors=[{'fmt': 80, 'clear': [0, 0, 0, 1]}, {'fmt': 70, 'clear': [0, 0, 0, 0]}],
                     draws=[{'verts': TRI, 'count': 3}])),
        ('blend', base(blend=True, draws=[tri(col=(1, 0, 0, 0.5))])),
        ('big256-inst100', base(vs='vs_inst', fs='fs_col', w=256, h=256, draws=[{'verts': TRI, 'count': 3, 'instances': 100}])),
        ('upos-r32', base(fs='fs_upos', colors=[{'fmt': 53, 'clear': [0, 0, 0, 0]}], draws=[{'verts': QUAD, 'count': 6}])),
        ('upos-r32-200x120', base(fs='fs_upos', w=200, h=120, colors=[{'fmt': 53, 'clear': [0, 0, 0, 0]}],
                                  draws=[{'verts': QUAD, 'count': 6}])),
    ]

# ---------------- texture layouts (R7) ----------------
def tex_cases():
    p = lambda w, h, m=0xa5000000: u32s([m | y << 12 | x for y in range(h) for x in range(w)])
    return [
        ('rgba8-64', {'fmt': 70, 'w': 64, 'h': 64, 'usage': 1, 'init': p(64, 64), 'readback': False}),
        ('rgba8-128x32', {'fmt': 70, 'w': 128, 'h': 32, 'usage': 1, 'init': p(128, 32, 0xa6000000)}),
        ('r32u-64', {'fmt': 53, 'w': 64, 'h': 64, 'usage': 1, 'init': p(64, 64, 0xa7000000)}),
        ('bgra8-256', {'fmt': 80, 'w': 256, 'h': 256, 'usage': 1, 'init': p(256, 256, 0xa8000000)}),
        ('rgba8-64-mip1', {'fmt': 70, 'w': 64, 'h': 64, 'mips': True, 'level': 1, 'usage': 1, 'init': p(32, 32, 0xa9000000)}),
        ('rgba8-rt-64', {'fmt': 70, 'w': 64, 'h': 64, 'usage': 5, 'init': p(64, 64, 0xaa000000)}),
        ('rgba8-17x5', {'fmt': 70, 'w': 17, 'h': 5, 'usage': 1, 'init': p(17, 5, 0xab000000)}),
    ]

# ---------------- USC ISA corpus (R2) ----------------
TYPES = {	# name: (struct fmt, bits, signed, float)
    'float': ('f', 32, True, True), 'half': ('e', 16, True, True),
    'int': ('i', 32, True, False), 'uint': ('I', 32, False, False),
    'short': ('h', 16, True, False), 'ushort': ('H', 16, False, False),
    'char': ('b', 8, True, False), 'uchar': ('B', 8, False, False),
}
FA = [0.0, 1.0, -1.0, 0.5, 2.0, 3.25, -7.5, 1e-3, 1e10, math.inf, -math.inf, math.nan, 1e-40, -0.0, math.pi, 100.0]
FB = [1.0, 3.0, 0.25, -2.0, 0.5, 7.0, 2.5, -1e-3, 1e-10, 1.0, 2.0, 1.0, 1e-40, 5.0, -1.5, 0.125]
FC = [2.0, -1.0, 4.0, 0.75, 1.0, -3.0, 0.5, 9.0, 1.0, 0.0, 1.0, 0.5, 0.0, 1.0, 2.0, -100.0]
IA = [0, 1, -1, 2, 3, 7, -8, 0x7fffffff, -0x80000000, 12345, -12345, 31, 32, 0x55555555, -0x55555556, 100]
IB = [3, 1, 2, -3, 5, 4, 3, 2, 7, 11, -7, 1, 33, 9, 6, -13]
IC = [100, 50, -50, 7, 9, 1000, -1, 3, 8, 12345, 40, 77, 2, 255, 1, 1]

def clampint(v, bits, signed):
    m = (1 << bits) - 1
    v &= m
    if signed and v >> (bits - 1):
        v -= 1 << bits
    return v

def vals(t, which):
    fmt, bits, signed, flt = TYPES[t]
    src = (FA, FB, FC)[which] if flt else (IA, IB, IC)[which]
    if flt:
        if t == 'half':
            src = [x if (math.isnan(x) or math.isinf(x) or abs(x) < 65504) else math.copysign(65504, x) for x in src]
        return struct.pack('<16' + fmt, *src)
    return struct.pack('<16' + fmt, *[clampint(v, bits, signed) for v in src])

INT_OPS = [
    ('add', 'x + y'), ('sub', 'x - y'), ('mul', 'x * y'), ('div', 'y != 0 ? x / y : T(0)'), ('mod', 'y != 0 ? x % y : T(0)'),
    ('and', 'x & y'), ('or', 'x | y'), ('xor', 'x ^ y'), ('not', '~x'), ('neg', '-x'),
    ('shl', 'x << (y & (BITS - 1))'), ('shr', 'x >> (y & (BITS - 1))'), ('min', 'min(x, y)'), ('max', 'max(x, y)'),
    ('clamp', 'clamp(x, min(y, z), max(y, z))'), ('abs', 'T(abs(x))'), ('mad', 'x * y + z'), ('mulhi', 'mulhi(x, y)'),
    ('popcount', 'popcount(x)'), ('clz', 'clz(x)'), ('ctz', 'ctz(x)'), ('reverse_bits', 'reverse_bits(x)'),
    ('rotate', 'rotate(x, y)'), ('absdiff', 'T(absdiff(x, y))'), ('addsat', 'addsat(x, y)'), ('subsat', 'subsat(x, y)'),
    ('hadd', 'hadd(x, y)'), ('rhadd', 'rhadd(x, y)'), ('lt', 'x < y ? x : z'), ('eq', 'x == y ? z : y'), ('ge', 'x >= y ? T(1) : T(0)'),
    ('select', 'select(x, y, x > z)'), ('imm_add', 'x + T(0x5A)'), ('imm_mul', 'x * T(13)'), ('extract', 'extract_bits(x, 3, 5)'),
    ('insert', 'insert_bits(x, y, 4, 6)'),
]
INT32_ONLY = [('mad24', 'mad24(x, y, z)'), ('mul24', 'mul24(x, y)'), ('imm32', 'x ^ T(0x12345678)'), ('madhi', 'madhi(x, y, z)')]
FLT_OPS = [
    ('add', 'x + y'), ('sub', 'x - y'), ('mul', 'x * y'), ('div', 'x / y'), ('fma', 'fma(x, y, z)'), ('mad', 'x * y + z'),
    ('min', 'min(x, y)'), ('max', 'max(x, y)'), ('fmin', 'fmin(x, y)'), ('fmax', 'fmax(x, y)'), ('abs', 'abs(x)'), ('neg', '-x'),
    ('sqrt', 'sqrt(x)'), ('rsqrt', 'rsqrt(x)'), ('recip', 'T(1) / x'), ('sin', 'sin(x)'), ('cos', 'cos(x)'), ('tan', 'tan(x)'),
    ('asin', 'asin(x)'), ('acos', 'acos(x)'), ('atan', 'atan(x)'), ('atan2', 'atan2(x, y)'), ('sinh', 'sinh(x)'),
    ('exp', 'exp(x)'), ('exp2', 'exp2(x)'), ('exp10', 'exp10(x)'), ('log', 'log(x)'), ('log2', 'log2(x)'), ('log10', 'log10(x)'),
    ('pow', 'pow(x, y)'), ('powr', 'powr(x, y)'), ('floor', 'floor(x)'), ('ceil', 'ceil(x)'), ('trunc', 'trunc(x)'),
    ('round', 'round(x)'), ('rint', 'rint(x)'), ('fract', 'fract(x)'), ('step', 'step(x, y)'), ('smoothstep', 'smoothstep(x, y, z)'),
    ('saturate', 'saturate(x)'), ('clamp', 'clamp(x, y, z)'), ('mix', 'mix(x, y, z)'), ('sign', 'sign(x)'), ('fmod', 'fmod(x, y)'),
    ('copysign', 'copysign(x, y)'), ('fdim', 'fdim(x, y)'), ('isnan', 'isnan(x) ? T(1) : T(0)'), ('isinf', 'isinf(x) ? T(1) : T(0)'),
    ('lt', 'x < y ? x : z'), ('le', 'x <= y ? z : y'), ('eq', 'x == y ? T(1) : T(2)'), ('ne', 'x != y ? x : y'),
    ('select', 'select(x, y, x > z)'), ('dot2', 'dot(vec<T, 2>(x, y), vec<T, 2>(y, z))'), ('dot4', 'dot(vec<T, 4>(x, y, z, x), vec<T, 4>(z, y, x, y))'),
    ('length2', 'length(vec<T, 2>(x, y))'), ('cross_x', 'cross(vec<T, 3>(x, y, z), vec<T, 3>(z, x, y)).x'),
    ('fast_sin', 'fast::sin(x)'), ('fast_exp2', 'fast::exp2(x)'), ('fast_rsqrt', 'fast::rsqrt(x)'),
    ('precise_sin', 'precise::sin(x)'), ('precise_div', 'precise::divide(x, y)'),
    ('imm', 'x + T(0.375)'), ('imm_mul', 'x * T(-3.5)'), ('imm_big', 'x + T(1234.5678)'),
]
FLT32_ONLY = [('fast_div', 'fast::divide(x, y)'), ('ldexp', 'ldexp(x, int(y))'), ('frexp_e', 'T(({ int e; frexp(x, e); e; }))')]
CONVS = [	# name, in type, out type, expr
    ('f2i', 'float', 'int', 'int(x)'), ('f2u', 'float', 'uint', 'uint(x)'), ('f2h', 'float', 'half', 'half(x)'),
    ('h2f', 'half', 'float', 'float(x)'), ('f2s', 'float', 'short', 'short(x)'), ('f2uc', 'float', 'uchar', 'uchar(x)'),
    ('i2f', 'int', 'float', 'float(x)'), ('u2f', 'uint', 'float', 'float(x)'), ('i2h', 'int', 'half', 'half(x)'),
    ('h2i', 'half', 'int', 'int(x)'), ('s2f', 'short', 'float', 'float(x)'), ('uc2f', 'uchar', 'float', 'float(x)'),
    ('i2s', 'int', 'short', 'short(x)'), ('s2i', 'short', 'int', 'int(x)'), ('us2u', 'ushort', 'uint', 'uint(x)'),
    ('c2i', 'char', 'int', 'int(x)'), ('i2uc', 'int', 'uchar', 'uchar(x)'), ('f2u_bits', 'float', 'uint', 'as_type<uint>(x)'),
    ('u2f_bits', 'uint', 'float', 'as_type<float>(x)'), ('h2us_bits', 'half', 'ushort', 'as_type<ushort>(x)'),
    ('pack_unorm4x8', 'float', 'uint', 'pack_float_to_unorm4x8(float4(x, y, z, 0.5))'),
    ('unpack_unorm4x8', 'uint', 'float', 'unpack_unorm4x8_to_float(x).y'),
    ('pack_half2', 'float', 'uint', 'as_type<uint>(half2(x, y))'),
]
MEM = [	# name, type, body (x,y,z from a,b,c at i), threads
    ('ld_off1', 'uint', 'o[i] = a[(i + 1) & 15];'), ('ld_rev', 'uint', 'o[i] = a[15 - i];'), ('st_scatter', 'uint', 'o[(i * 5) & 15] = x;'),
    ('gather', 'uint', 'o[i] = a[b[i] & 15];'), ('ld_vec4', 'uint', 'o[i] = ((device const uint4 *)a)[i >> 2][i & 3];'),
    ('st_vec2', 'uint', 'if (i < 8) ((device uint2 *)o)[i] = uint2(x, y);'),
    ('ld_u8', 'uint', 'o[i] = ((device const uchar *)a)[i * 3];'), ('st_u16', 'uint', '((device ushort *)o)[i] = ushort(x);'),
    ('branch', 'int', 'if (x > y) o[i] = x; else o[i] = z * 2;'), ('loop', 'int', 'int s = 0; for (int k = 0; k < (x & 7); k++) s += y; o[i] = s;'),
    ('while', 'uint', 'uint v = x; uint n = 0; while (v != 0 && n < 40) { v >>= 1; n++; } o[i] = n;'),
    ('nested', 'int', 'int r = 0; if (x > 0) { if (y > 0) r = 1; else r = 2; } else { r = z > 0 ? 3 : 4; } o[i] = r;'),
    ('early_ret', 'uint', 'if (x == 0) return; o[i] = y;'), ('switch', 'int', 'switch (x & 3) { case 0: o[i] = y; break; case 1: o[i] = z; break; default: o[i] = y + z; }'),
    ('atomic_add', 'uint', 'atomic_fetch_add_explicit((device atomic_uint *)&o[0], x, memory_order_relaxed);'),
    ('atomic_max', 'int', 'atomic_fetch_max_explicit((device atomic_int *)&o[1], x, memory_order_relaxed);'),
    ('atomic_xchg', 'uint', 'o[i] = atomic_exchange_explicit((device atomic_uint *)&o[0], x, memory_order_relaxed);'),
    ('atomic_cas', 'uint', 'uint e = 0; atomic_compare_exchange_weak_explicit((device atomic_uint *)&o[2], &e, x, memory_order_relaxed, memory_order_relaxed);'),
    ('atomic_and', 'uint', 'atomic_fetch_and_explicit((device atomic_uint *)&o[3], x, memory_order_relaxed);'),
    ('barrier_dev', 'uint', 'o[i] = x; threadgroup_barrier(mem_flags::mem_device); o[(i + 1) & 15] += 1;'),
    ('many_regs', 'float', 'float s0 = x, s1 = y, s2 = z, s3 = x * y; for (int k = 0; k < 4; k++) { s0 = fma(s0, s1, s2); s1 = s1 * s3 + s0; s2 = s2 - s1; s3 = s3 + s2 * s0; } o[i] = s0 + s1 + s2 + s3;'),
    ('tid_all', 'uint', 'o[i] = i;'),
]

KHEAD = 'kernel void k(device const T *a [[buffer(0)]], device const T *b [[buffer(1)]], device const T *c [[buffer(2)]], device R *o [[buffer(3)]], uint i [[thread_position_in_grid]])'

def kernel(t, r, body):
    return ('#define T %s\n#define R %s\n#define BITS %d\n' % (t, r, TYPES[t][1]) + KHEAD + ' { T x = a[i], y = b[i], z = c[i]; ' + body + ' }')

def spec_for(src, t, threads=16):
    return {'src': src, 'bufs': [{'len': 64, 'init': vals(t, 0).hex().ljust(128, '0')},
                                 {'len': 64, 'init': vals(t, 1).hex().ljust(128, '0')},
                                 {'len': 64, 'init': vals(t, 2).hex().ljust(128, '0')}, {'len': 64}],
            'passes': [[{'fn': 'k', 'grid': [1, 1, 1], 'tg': [threads, 1, 1]}]]}

def corpus():
    out = []
    for t in ('int', 'uint', 'short', 'ushort', 'char', 'uchar'):
        for n, e in INT_OPS + (INT32_ONLY if TYPES[t][1] == 32 else []):
            out.append(('%s.%s' % (t, n), spec_for(kernel(t, t, 'o[i] = R(%s);' % e), t), {'type': t, 'op': n, 'expr': e}))
    for t in ('float', 'half'):
        for n, e in FLT_OPS + (FLT32_ONLY if t == 'float' else []):
            out.append(('%s.%s' % (t, n), spec_for(kernel(t, t, 'o[i] = R(%s);' % e), t), {'type': t, 'op': n, 'expr': e}))
    for n, ti, to, e in CONVS:
        out.append(('conv.' + n, spec_for(kernel(ti, to, 'o[i] = %s;' % e), ti), {'type': ti, 'out': to, 'op': n, 'expr': e}))
    for n, t, body in MEM:
        out.append(('mem.' + n, spec_for(kernel(t, t, body), t), {'type': t, 'op': n, 'body': body}))
    # the same op with operands swapped / reused: register-field decoding
    for n, e in [('add_yx', 'y + x'), ('add_xx', 'x + x'), ('add_xz', 'x + z'), ('add_zy', 'z + y'), ('add3', 'x + y + z')]:
        out.append(('regs.' + n, spec_for(kernel('uint', 'uint', 'o[i] = R(%s);' % e), 'uint'), {'type': 'uint', 'op': n, 'expr': e}))
        out.append(('regsf.' + n, spec_for(kernel('float', 'float', 'o[i] = R(%s);' % e), 'float'), {'type': 'float', 'op': n, 'expr': e}))
    # immediates sweep (encoding of constants in different ALU ops)
    for v in (0, 1, 2, 0x3f, 0x40, 0x7f, 0x80, 0xff, 0x100, 0x3ff, 0x400, 0x7fff, 0x8000, 0xffff, 0x10000, 0x12345678, 0xffffffff):
        out.append(('imm.add.%x' % v, spec_for(kernel('uint', 'uint', 'o[i] = x + 0x%xu;' % v), 'uint'), {'type': 'uint', 'op': 'imm_add', 'imm': v}))
        out.append(('imm.and.%x' % v, spec_for(kernel('uint', 'uint', 'o[i] = x & 0x%xu;' % v), 'uint'), {'type': 'uint', 'op': 'imm_and', 'imm': v}))
    for v in (0.0, 1.0, -1.0, 0.5, 2.0, 1.5, 100.0, 1e-3, 3.14159265, 65504.0, 1e20):
        out.append(('imm.fmul.%r' % v, spec_for(kernel('float', 'float', 'o[i] = x * %r;' % v if 'e' not in repr(v) else 'o[i] = x * %sf;' % repr(v)), 'float'),
                    {'type': 'float', 'op': 'imm_fmul', 'imm': v}))
    return out

# ---------------- graphics capture (gpugfx.py, re/GPU-BRINGUP.md 8.85): gpusession.js gfx() specs ----------------
GSRC = RSRC + '''
struct VA { float4 pos [[attribute(0)]]; float4 col [[attribute(1)]]; };
vertex VO vs_attr(VA a [[stage_in]]) { VO o; o.pos = a.pos; o.col = a.col; o.uv = a.pos.xy * 0.5 + 0.5; return o; }
struct VP { float4 pos [[position]]; float4 col; float ps [[point_size]]; };
vertex VP vs_pt(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) {
    VP o; o.pos = v[vid]; o.col = float4(1, vid & 1, (vid >> 1) & 1, 1); o.ps = 8.0; return o; }
fragment float4 fs_pt(VP in [[stage_in]], float2 pc [[point_coord]]) { return float4(pc, in.col.z, 1); }
vertex VO vs_many(uint vid [[vertex_id]], uint iid [[instance_id]], constant float4 *v [[buffer(0)]]) {
    VO o; float2 off = float2(iid % 128, (iid / 128) % 128) / 64.0 - 1.0 + 1.0 / 128.0;
    o.pos = float4(v[vid].xy * (1.5 / 128.0) + off, (iid % 7) / 8.0, 1);
    o.col = float4((iid & 1), (iid >> 1) & 1, (iid >> 2) & 1, 1); o.uv = 0; return o; }
fragment float4 fs_discard(VO in [[stage_in]]) { if (in.pos.x < 32.0) discard_fragment(); return in.col; }
struct FD { float4 c [[color(0)]]; float d [[depth(any)]]; };
fragment FD fs_depthout(VO in [[stage_in]]) { FD f; f.c = in.col; f.d = in.pos.x / 64.0; return f; }
fragment float4 fs_face(VO in [[stage_in]], bool ff [[front_facing]]) { return ff ? float4(1, 0, 0, 1) : float4(0, 0, 1, 1); }
fragment float4 fs_fbfetch(VO in [[stage_in]], float4 dst [[color(0)]]) { return dst.zyxw * 0.5 + in.col * 0.5; }
fragment half4 fs_half(VO in [[stage_in]]) { return half4(in.col); }
fragment uint4 fs_uint4(VO in [[stage_in]]) { return uint4(uint(in.pos.x), uint(in.pos.y), 0x5a, 0xa5); }
fragment float4 fs_tex2(VO in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {
    return t.sample(s, in.uv * 3.0 - 1.0); }
fragment float4 fs_texlod(VO in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {
    return t.sample(s, in.uv, level(1.0)); }
fragment float4 fs_tarr(VO in [[stage_in]], texture2d_array<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv, 1); }
fragment float4 fs_tcube(VO in [[stage_in]], texturecube<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, float3(in.uv * 2 - 1, 1)); }
fragment float4 fs_t3d(VO in [[stage_in]], texture3d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, float3(in.uv, 0.5)); }
fragment float4 fs_tex_t1(VO in [[stage_in]], texture2d<float> t [[texture(1)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }
fragment float4 fs_tex_t3s2(VO in [[stage_in]], texture2d<float> t [[texture(3)]], sampler s [[sampler(2)]]) { return t.sample(s, in.uv); }
fragment float4 fs_tex_s1(VO in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(1)]]) { return t.sample(s, in.uv); }
fragment float4 fs_tex_two(VO in [[stage_in]], texture2d<float> a [[texture(0)]], texture2d<float> b [[texture(1)]],
                           sampler s [[sampler(0)]]) { return a.sample(s, in.uv) * 0.5 + b.sample(s, in.uv.yx) * 0.5; }
fragment float4 fs_tex_two_s2(VO in [[stage_in]], texture2d<float> a [[texture(0)]], texture2d<float> b [[texture(1)]],
                              sampler s0 [[sampler(0)]], sampler s1 [[sampler(1)]]) { return a.sample(s0, in.uv) + b.sample(s1, in.uv); }
fragment float4 fs_tex_mul(VO in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv) * float4(0.5, 0.25, 1, 1); }
fragment float4 fs_tex_read(VO in [[stage_in]], texture2d<float> t [[texture(0)]]) { return t.read(uint2(in.pos.xy) / 4); }
fragment float4 fs_discard2(VO in [[stage_in]]) { if (in.col.x < 0.3) discard_fragment(); return in.col; }
vertex VO vs_if(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) {
    VO o; o.pos = v[vid]; o.uv = 0; float4 c = float4(0, 0, 0, 1);
    if (vid == 0) c.x = 1; else if (vid == 1) c.y = 1; else { for (uint k = 0; k < vid; k++) c.z += 0.4; }
    o.col = c; return o; }
fragment float4 fs_if(VO in [[stage_in]]) { float4 c = in.col; if (c.x < 0.25) c.x = 1.0; else c.y = 0.0; return c; }
fragment float4 fs_loop(VO in [[stage_in]]) { float s = 0; for (int k = 0; k < int(in.pos.x) % 7; k++) s += 0.1; return float4(s, in.col.yzw); }
fragment float4 fs_sel(VO in [[stage_in]]) { return in.col.x < 0.5 ? in.col : in.col.zyxw; }
struct MRT4 { float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]]; float4 d [[color(3)]]; };
fragment MRT4 fs_mrt4(VO in [[stage_in]]) { MRT4 m; m.a = in.col; m.b = 1 - in.col; m.c = in.col.yzxw; m.d = float4(in.uv, 0, 1); return m; }
'''
# MTLPixelFormat: value, bytes per pixel
FMTS = {'r8': (10, 1), 'rg8': (30, 2), 'b5g6r5': (40, 2), 'r16f': (25, 2), 'r32u': (53, 4), 'r32f': (55, 4),
        'rgba8': (70, 4), 'rgba8srgb': (71, 4), 'rgba8u': (73, 4), 'bgra8': (80, 4), 'bgra8srgb': (81, 4),
        'rgb10a2': (90, 4), 'rgba16f': (115, 8), 'rgba32f': (125, 16)}
STRIP = f4(-0.8, -0.8, 0, 1, -0.8, 0.8, 0, 1, 0.8, -0.8, 0, 1, 0.8, 0.8, 0, 1)
PTS = f4(-0.5, -0.5, 0, 1, 0.5, -0.5, 0, 1, 0, 0.5, 0, 1, 0.25, 0.25, 0, 1)
IDX = struct.pack('<6H', 0, 1, 2, 2, 1, 3).hex()
BACK = f4(-0.5, -0.5, 0, 1, 0, 0.5, 0, 1, 0.5, -0.5, 0, 1)	# clockwise in Metal's window space

def gcol(fmt='bgra8', clear=(0.25, 0.5, 0.75, 1.0), **k):
    v, b = FMTS[fmt]
    return dict({'fmt': v, 'bpp': b, 'clear': list(clear)}, **k)
def gdraw(vs='vs', fs='fs_solid', verts=TRI, count=3, col=(1, 0, 0, 1), **k):
    d = {'vs': vs, 'fs': fs, 'verts': verts, 'count': count}
    if fs == 'fs_solid':
        d['fbytes'] = f4(*col)
    d.update(k)
    return d
def gspec(passes, w=64, h=64, **k):
    return dict({'src': GSRC, 'w': w, 'h': h, 'passes': passes}, **k)
def gpass(colors=None, draws=(), **k):
    return dict({'colors': colors or [gcol()], 'draws': list(draws)}, **k)
def pattern(w, h, bpp=4, m=0xa5):
    if bpp == 4:
        return u32s([m << 24 | (y & 0xfff) << 12 | (x & 0xfff) for y in range(h) for x in range(w)])
    return bytes((x * 7 + y * 13 + m) & 0xff for y in range(h) for x in range(w * bpp)).hex()

def gfx_cases():
    c = []
    A = c.append
    # 1. clears: sizes (tiling, macrotiles, partial tiles) and formats (PBE state, clear colour packing)
    for w, h in [(1, 1), (16, 16), (32, 32), (33, 17), (64, 64), (100, 50), (256, 256), (1024, 1024), (750, 1334), (2048, 2048)]:
        A(('clear-%dx%d' % (w, h), gspec([gpass()], w, h, readback='hash')))
    for f in FMTS:
        A(('clearfmt-' + f, gspec([gpass([gcol(f, (0.25, 0.5, 0.75, 1.0) if f not in ('r32u', 'rgba8u') else (0x12, 0x34, 0x56, 0x78))])])))
    A(('clear-mrt4', gspec([gpass([gcol('bgra8'), gcol('rgba8', (1, 0, 0, 1)), gcol('rgba16f', (0, 1, 0, 1)), gcol('r32f', (0.5, 0, 0, 0))])])))
    # 2. one triangle, then primitive types and draw forms (VDM/PPP, index fetch, point/line set-up)
    A(('tri', gspec([gpass(draws=[gdraw()])])))
    A(('tri-1x1', gspec([gpass(draws=[gdraw()])], 1, 1)))
    A(('tri-big-offset', gspec([gpass(draws=[gdraw(verts=TRI2, col=(0, 1, 0, 1))])], 256, 256)))
    A(('tri-two-draws', gspec([gpass(draws=[gdraw(), gdraw(verts=TRI2, col=(0, 0, 1, 1))])])))
    A(('tri-start3', gspec([gpass(draws=[gdraw(verts=TRI + TRI2, count=3, start=3)])])))
    A(('points', gspec([gpass(draws=[gdraw('vs_pt', 'fs_pt', PTS, 4, prim=0)])])))
    A(('lines', gspec([gpass(draws=[gdraw(verts=PTS, count=4, prim=1)])])))
    A(('linestrip', gspec([gpass(draws=[gdraw(verts=PTS, count=4, prim=2)])])))
    A(('tristrip', gspec([gpass(draws=[gdraw(verts=STRIP, count=4, prim=4)])])))
    A(('indexed', gspec([gpass(draws=[gdraw(verts=STRIP, count=6, indices=IDX)])])))
    A(('instanced', gspec([gpass(draws=[gdraw('vs_inst', 'fs_col', instances=100)])], 256, 256)))
    A(('varying', gspec([gpass(draws=[gdraw(fs='fs_col')])])))
    A(('stagein', gspec([gpass(draws=[{'vs': 'vs_attr', 'fs': 'fs_col', 'count': 3,
                                       'vdesc': [{'fmt': 31, 'offset': 0}, {'fmt': 31, 'offset': 16}], 'stride': 32,
                                       'vbytes': f4(-0.5, -0.5, 0, 1, 1, 0, 0, 1, 0.5, -0.5, 0, 1, 0, 1, 0, 1, 0, 0.5, 0, 1, 0, 0, 1, 1)}])])))
    # 3. raster state
    A(('scissor', gspec([gpass(draws=[gdraw(scissor=[8, 16, 24, 20])])])))
    A(('viewport', gspec([gpass(draws=[gdraw(viewport=[16, 8, 32, 40, 0.0, 1.0])])])))
    A(('cull-back', gspec([gpass(draws=[gdraw(verts=BACK, cull=2), gdraw(col=(0, 1, 0, 1), cull=2)])])))
    A(('cull-front-ccw', gspec([gpass(draws=[gdraw(verts=BACK, cull=1, ccw=True)])])))
    A(('fill-lines', gspec([gpass(draws=[gdraw(lines=True)])])))
    A(('frontfacing', gspec([gpass(draws=[gdraw(fs='fs_face'), gdraw(verts=BACK, fs='fs_face')])])))
    # 4. depth / stencil (ISP, ZLS load/store)
    A(('depth-less', gspec([gpass(depth={'fmt': 252}, draws=[gdraw(verts=FAR, col=(0, 0, 1, 1), depth={'func': 1, 'write': 1}),
                                                             gdraw(verts=NEAR, col=(1, 1, 0, 1), depth={'func': 1, 'write': 1})])])))
    A(('depth-greater-clear0', gspec([gpass(depth={'fmt': 252, 'clear': 0.0}, draws=[gdraw(verts=NEAR, depth={'func': 4, 'write': 1})])])))
    A(('depth-store', gspec([gpass(depth={'fmt': 252, 'store': 1}, draws=[gdraw(verts=NEAR, depth={'func': 1, 'write': 1})])])))
    A(('depthout', gspec([gpass(depth={'fmt': 252}, draws=[gdraw(fs='fs_depthout', depth={'func': 1, 'write': 1})])])))
    A(('stencil-d32s8', gspec([gpass(depth={'fmt': 260, 'stencil': 0}, draws=[
        gdraw(verts=TRI2, col=(0, 1, 0, 1), stencil={'func': 7, 'pass': 2, 'ref': 1}),
        gdraw(col=(1, 0, 0, 1), stencil={'func': 2, 'ref': 1})])])))
    A(('stencil-s8', gspec([gpass(depth={'fmt': 253, 'stencil': 3}, draws=[gdraw(stencil={'func': 2, 'ref': 3})])])))
    # 5. load / store actions, MSAA
    A(('load', gspec([gpass([gcol('bgra8', load=1, init=pattern(64, 64))], draws=[gdraw()])])))
    A(('load-nodraw', gspec([gpass([gcol('bgra8', load=1, init=pattern(64, 64))])])))
    A(('dontcare-draw', gspec([gpass([gcol('bgra8', load=0)], draws=[gdraw(verts=QUAD, count=6)])])))
    A(('msaa4', gspec([gpass(samples=4, draws=[gdraw()])])))
    A(('msaa4-depth', gspec([gpass(samples=4, depth={'fmt': 252}, draws=[gdraw(depth={'func': 1, 'write': 1})])])))
    # 6. blending and write masks (fragment epilogue)
    A(('blend-alpha', gspec([gpass(draws=[gdraw(col=(1, 0, 0, 0.5), blend={'src': 4, 'dst': 5})])])))
    A(('blend-add', gspec([gpass(draws=[gdraw(col=(0.5, 0.25, 0, 1), blend={'src': 1, 'dst': 1})])])))
    A(('blend-min', gspec([gpass(draws=[gdraw(col=(0.5, 0.25, 0, 1), blend={'src': 1, 'dst': 1, 'op': 3})])])))
    A(('mask-r', gspec([gpass(draws=[gdraw(col=(1, 1, 1, 1), mask=8)])])))
    A(('fbfetch', gspec([gpass(draws=[gdraw(fs='fs_fbfetch')])])))
    A(('discard', gspec([gpass(draws=[gdraw(fs='fs_discard', verts=QUAD, count=6)])])))
    A(('mrt2', gspec([gpass([gcol('bgra8'), gcol('rgba8')], draws=[gdraw(fs='fs_mrt')])])))
    A(('mrt4', gspec([gpass([gcol('bgra8'), gcol('rgba8'), gcol('rgba16f'), gcol('rgba8')], draws=[gdraw(fs='fs_mrt4')])])))
    A(('half-rgba16f', gspec([gpass([gcol('rgba16f')], draws=[gdraw(fs='fs_half')])])))
    A(('uint-rgba8u', gspec([gpass([gcol('rgba8u', (0, 0, 0, 0))], draws=[gdraw(fs='fs_uint4')])])))
    # 7. textures (TPU state words, sampler words, layouts)
    tex = lambda fmt='rgba8', w=16, h=16, **k: dict({'fmt': FMTS[fmt][0], 'bpp': FMTS[fmt][1], 'w': w, 'h': h, 'usage': 1,
                                                     'init': pattern(w, h, FMTS[fmt][1])}, **k)
    A(('tex-nearest', gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[tex()])])])))
    A(('tex-linear', gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[tex()], sampler={'linear': 1})])])))
    A(('tex-repeat', gspec([gpass(draws=[gdraw(fs='fs_tex2', verts=QUAD, count=6, textures=[tex()], sampler={'repeat': 1})])])))
    A(('tex-r8', gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[tex('r8')])])])))
    A(('tex-rgba16f', gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[tex('rgba16f')])])])))
    A(('tex-npot-17x5', gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[tex(w=17, h=5)])])])))
    A(('tex-mip-lod1', gspec([gpass(draws=[gdraw(fs='fs_texlod', verts=QUAD, count=6, textures=[{'from': 'mip'}], sampler={'mip': 2})])],
                             blits_before=[{'op': 'buf2tex', 'name': 'mip', 'fmt': 70, 'w': 32, 'h': 32, 'mips': True,
                                            'init': pattern(32, 32)}, {'op': 'mipmaps', 'from': 'mip'}])))
    A(('tex-2darray', gspec([gpass(draws=[gdraw(fs='fs_tarr', verts=QUAD, count=6, textures=[{'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'type': 3, 'arr': 4}])])])))
    A(('tex-cube', gspec([gpass(draws=[gdraw(fs='fs_tcube', verts=QUAD, count=6, textures=[{'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'type': 5}])])])))
    A(('tex-3d', gspec([gpass(draws=[gdraw(fs='fs_t3d', verts=QUAD, count=6, textures=[{'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'type': 7, 'depth3d': 8}])])])))
    # 9.32: where the sample instruction finds its state: texture / sampler indices, two textures, sample + ALU
    A(('tex-t1', gspec([gpass(draws=[gdraw(fs='fs_tex_t1', verts=QUAD, count=6, textures=[tex(idx=1)])])])))
    A(('tex-t3s2', gspec([gpass(draws=[gdraw(fs='fs_tex_t3s2', verts=QUAD, count=6, textures=[tex(idx=3)],
                                              samplers=[{'idx': 2}])])])))
    A(('tex-s1', gspec([gpass(draws=[gdraw(fs='fs_tex_s1', verts=QUAD, count=6, textures=[tex()], samplers=[{'idx': 1}])])])))
    A(('tex-two', gspec([gpass(draws=[gdraw(fs='fs_tex_two', verts=QUAD, count=6, textures=[tex(), tex('rgba8', 8, 8, idx=1)])])])))
    A(('tex-two-s2', gspec([gpass(draws=[gdraw(fs='fs_tex_two_s2', verts=QUAD, count=6, textures=[tex(), tex('rgba8', 8, 8, idx=1)],
                                                samplers=[{'idx': 0}, {'idx': 1, 'linear': 1}])])])))
    A(('tex-mul', gspec([gpass(draws=[gdraw(fs='fs_tex_mul', verts=QUAD, count=6, textures=[tex()])])])))
    # texture format words, sampler bits, discard, vertex control flow (one iOS boot)
    for fn in ('bgra8', 'rgba8srgb', 'bgra8srgb', 'rgb10a2', 'rg8', 'r16f', 'r32f', 'rgba32f', 'b5g6r5'):
        A(('texfmt-' + fn, gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[tex(fn)])])])))
    for sn, sm in (('mirror', {'sa': 3, 'ta': 3}), ('clampzero', {'sa': 4, 'ta': 4}), ('urepeat-vclamp', {'sa': 2, 'ta': 0}),
                   ('minlin-magnear', {'minf': 1, 'magf': 0}), ('mirrorclamp', {'sa': 1, 'ta': 1})):
        A(('smp-' + sn, gspec([gpass(draws=[gdraw(fs='fs_tex2', verts=QUAD, count=6, textures=[tex()], sampler=sm)])])))
    A(('fs-discard2', gspec([gpass(draws=[gdraw(fs='fs_discard2')])])))
    A(('vs-if', gspec([gpass(draws=[gdraw(vs='vs_if', fs='fs_col')])])))
    A(('fs-if', gspec([gpass(draws=[gdraw(fs='fs_if')])])))
    A(('fs-loop', gspec([gpass(draws=[gdraw(fs='fs_loop')])])))
    A(('fs-sel', gspec([gpass(draws=[gdraw(fs='fs_sel')])])))
    A(('tex-read', gspec([gpass(draws=[gdraw(fs='fs_tex_read', verts=QUAD, count=6, textures=[tex()])])])))
    for cn, cf in (('etc2', 180), ('astc4x4', 204), ('pvrtc4', 166), ('eac-r11', 170)):	# MTLPixelFormat ETC2_RGB8, ASTC_4x4_LDR, PVRTC_RGBA_4BPP, EAC_R11Unorm
        A(('tex-' + cn, gspec([gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[{'fmt': cf, 'w': 16, 'h': 16, 'usage': 1}])])])))
    # linear (buffer-backed) colour targets: what a scanout buffer is
    A(('linear-rt', gspec([gpass([gcol('bgra8', linear=True)], draws=[gdraw(fs='fs_col')])])))
    A(('linear-rt-750x1334', gspec([gpass([gcol('bgra8', linear=True)], draws=[gdraw(fs='fs_col')])], 750, 1334, readback='hash')))
    # occlusion queries, depth bias, alpha to coverage
    A(('occlusion', gspec([gpass(depth={'fmt': 252}, visibility=2, draws=[
        gdraw(verts=NEAR, depth={'func': 1, 'write': 1}, occlusion=[2, 0]),
        gdraw(verts=FAR, depth={'func': 1, 'write': 1}, occlusion=[1, 8])])])))
    A(('depthbias', gspec([gpass(depth={'fmt': 252}, draws=[gdraw(verts=NEAR, depth={'func': 1, 'write': 1}, depthbias=[100.0, 2.0, 0.0])])])))
    A(('a2c', gspec([gpass(samples=4, draws=[gdraw(col=(1, 0, 0, 0.5), a2c=1)])])))
    # several command buffers in flight
    A(('cbs-4', gspec([gpass(draws=[gdraw()])], cbs=4)))
    # 8. several passes in one command buffer: render to texture, then sample it; same target twice (load)
    A(('rtt-2pass', gspec([gpass([gcol('rgba8')], draws=[gdraw(fs='fs_col')]),
                           gpass(draws=[gdraw(fs='fs_tex', verts=QUAD, count=6, textures=[{'from': 'p0c0'}])])])))
    A(('8-passes', gspec([gpass([gcol('bgra8', (i / 8.0, 0, 1 - i / 8.0, 1))], draws=[gdraw(col=(0, i / 8.0, 0, 1))]) for i in range(8)], 32, 32)))
    # 9. geometry load: parameter buffer use, macrotiles, partial renders / freelist growth
    A(('many-1k-256', gspec([gpass(depth={'fmt': 252}, draws=[gdraw('vs_many', 'fs_col', instances=1000, depth={'func': 1, 'write': 1})])], 256, 256, readback='hash')))
    A(('many-16k-1024', gspec([gpass(depth={'fmt': 252}, draws=[gdraw('vs_many', 'fs_col', instances=16384, depth={'func': 1, 'write': 1})])], 1024, 1024, readback='hash')))
    A(('many-200k-2048', gspec([gpass(depth={'fmt': 252}, draws=[gdraw('vs_many', 'fs_col', instances=200000, depth={'func': 1, 'write': 1})])], 2048, 2048, readback='hash')))
    # 10. blits (PDM blit / transfer path)
    A(('blit-fill', gspec([], blits_after=[{'op': 'fill', 'name': 'b', 'len': 4096, 'value': 0x5a}])))
    A(('blit-copybuf', gspec([], blits_after=[{'op': 'copybuf', 'name': 'b', 'len': 8192, 'init': pattern(64, 32)}])))
    A(('blit-buf2tex', gspec([], blits_after=[{'op': 'buf2tex', 'name': 't', 'fmt': 70, 'w': 64, 'h': 64, 'init': pattern(64, 64)}])))
    A(('blit-tex2tex', gspec([], blits_after=[{'op': 'buf2tex', 'name': 't', 'fmt': 70, 'w': 64, 'h': 64, 'init': pattern(64, 64)},
                                             {'op': 'tex2tex', 'name': 't2', 'from': 't', 'fmt': 70}])))
    A(('blit-tex2buf', gspec([gpass([gcol('rgba8')], draws=[gdraw(fs='fs_col')])], blits_after=[{'op': 'tex2buf', 'name': 'b', 'from': 'p0c0'}])))
    A(('blit-mipmaps', gspec([], blits_after=[{'op': 'buf2tex', 'name': 't', 'fmt': 70, 'w': 64, 'h': 64, 'mips': True, 'init': pattern(64, 64)},
                                             {'op': 'mipmaps', 'from': 't'}])))
    return c

def epilogue_corpus():
    """fragment output programs: every format x blend x write mask (programs compiled per pipeline on PowerVR)"""
    c = []
    blends = {'none': None, 'alpha': {'src': 4, 'dst': 5}, 'add': {'src': 1, 'dst': 1}, 'mul': {'src': 6, 'dst': 0},
              'sub': {'src': 1, 'dst': 1, 'op': 1}}
    for f in FMTS:
        if f in ('r32u', 'rgba8u'):
            c.append(('epi-%s' % f, gspec([gpass([gcol(f, (0, 0, 0, 0))], draws=[gdraw(fs='fs_uint4')])], 16, 16)))
            continue
        for bn, b in blends.items():
            for m in (15, 8, 6):
                if m != 15 and bn not in ('none', 'alpha'):
                    continue
                d = gdraw(col=(0.75, 0.5, 0.25, 0.5), mask=m, **({'blend': b} if b else {}))
                c.append(('epi-%s-%s-m%d' % (f, bn, m), gspec([gpass([gcol(f)], draws=[d])], 16, 16)))
        c.append(('epi-%s-msaa4' % f, gspec([gpass([gcol(f)], samples=4, draws=[gdraw()])], 16, 16)))
    for n in (2, 3, 4):
        cols = [gcol('bgra8'), gcol('rgba8'), gcol('rgba16f'), gcol('r32f')][:n]
        c.append(('epi-mrt%d' % n, gspec([gpass(cols, draws=[gdraw(fs='fs_mrt4' if n > 2 else 'fs_mrt')])], 16, 16)))
    for fs in ('fs_col', 'fs_tex', 'fs_discard', 'fs_depthout', 'fs_face', 'fs_fbfetch', 'fs_half', 'fs_upos'):
        d = gdraw(fs=fs, **({'textures': [{'fmt': 70, 'w': 4, 'h': 4, 'usage': 1, 'init': pattern(4, 4)}]} if fs == 'fs_tex' else {}))
        fmt = 'r32u' if fs == 'fs_upos' else 'bgra8'
        c.append(('frag-' + fs, gspec([gpass([gcol(fmt, (0, 0, 0, 0))], depth={'fmt': 252} if fs == 'fs_depthout' else None,
                                             draws=[d])], 16, 16)))
    for vs in ('vs', 'vs_inst', 'vs_attr', 'vs_pt', 'vs_many'):
        pass	# vertex programs come with the gfx cases above
    return c

# ---------------- per-lane explicit mip level in vertex and compute samples (re/IOS-CAPTURE-VTXLOD.md) ----------------
# Our encoder knows only the vertex sample form `3d1a .. 05a8 .. 801c`, whose level is a common-store dword (one level
# per draw). These cases make Apple's compiler sample with a level that differs per lane (vertex_id, an attribute, a
# buffer value per thread), next to references with a draw-constant level (literal, uniform) and without a level.
# Every texture has one solid colour per mip level (gpusession.js filllevels): the result names the level read.
# Each case has its own Metal source, so a function the compiler rejects costs only its own case.
LVCOL = [0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff, 0xffffffff]	# rgba8 u32: level 0 red, 1 green, 2 blue, 3 yellow, 4 white
VHEAD = '''
struct VL { float4 pos [[position]]; float4 col; float ps [[point_size]]; };
struct VLA { float4 p [[attribute(0)]]; };
fragment float4 fs_vl(VL in [[stage_in]]) { return in.col; }
'''
# vertex functions: one point per vertex (VPTS: x, y, level, 1), the sampled colour as the point's colour
VFNS = {
    'lod-vid': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
               '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, v[vid].xy * 0.5 + 0.5, level(float(vid))); return o; }',
    'lod-attr': 'vertex VL vs_k(VLA a [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
                '    VL o; o.pos = float4(a.p.xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, a.p.xy * 0.5 + 0.5, level(a.p.z)); return o; }',
    'lod-uniform': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], constant float &lv [[buffer(2)]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
                   '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, v[vid].xy * 0.5 + 0.5, level(lv)); return o; }',
    'lod-const': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
                 '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, v[vid].xy * 0.5 + 0.5, level(2.0)); return o; }',
    'nolod': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
             '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, v[vid].xy * 0.5 + 0.5); return o; }',
    'read-lod': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], texture2d<float> t [[texture(0)]]) {\n'
                '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.read(uint2(vid & 1, 0), vid); return o; }',
    '3d-lod': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], texture3d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
              '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, float3(v[vid].xy * 0.5 + 0.5, 0.5), level(float(vid))); return o; }',
    '2darray-lod': 'vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], texture2d_array<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
                   '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = t.sample(s, v[vid].xy * 0.5 + 0.5, 3 - vid, level(float(vid))); return o; }',
}
VPTS = f4(-0.5, -0.5, 0.0, 1, 0.5, -0.5, 1.0, 1, -0.5, 0.5, 2.0, 1, 0.5, 0.5, 3.0, 1)	# level = z = vertex_id
# compute kernels: 16 threads, o[i] = the sample of thread i (level from i, or from a buffer read per thread);
# whole-number levels, so the nearest-mip result is exact: o[i] = LVCOL[level] as float4
KTEX = 'kernel void k(%s t [[texture(0)]], sampler s [[sampler(0)]], device float4 *o [[buffer(0)]], %suint i [[thread_position_in_grid]]) { %s }'
KFNS = {
    'lod-tid': ('texture2d<float>', '', 'o[i] = t.sample(s, float2(0.5), level(float(i & 3)));'),
    'lod-buf': ('texture2d<float>', 'device const float *lv [[buffer(1)]], ', 'o[i] = t.sample(s, float2(0.5), level(lv[i]));'),
    'lod-uniform': ('texture2d<float>', 'constant float &lv [[buffer(1)]], ', 'o[i] = t.sample(s, float2(0.5), level(lv));'),
    'lod-const': ('texture2d<float>', '', 'o[i] = t.sample(s, float2(0.5), level(2.0));'),
    'read-lod': ('texture2d<float>', '', 'o[i] = t.read(uint2(i & 1, 0), i >> 2);'),
    '3d-lod': ('texture3d<float>', '', 'o[i] = t.sample(s, float3(0.5), level(float(i & 3)));'),
    '3d-read-lod': ('texture3d<float>', '', 'o[i] = t.read(uint3(i & 1, 0, 0), i >> 2);'),
    '2darray-lod': ('texture2d_array<float>', '', 'o[i] = t.sample(s, float2(0.5), i & 3, level(float(i >> 2)));'),
}

def vtxlod_cases():
    """(name, 'gfx' | 'compute', spec) for gpugfx.py --set vtxlod"""
    out = []
    t2d = {'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'mips': True, 'levels': LVCOL}
    tex = {'3d-lod': dict(t2d, type=7, depth3d=16), '2darray-lod': dict(t2d, type=3, arr=4)}
    smp = {'mip': 1}	# nearest filters, nearest mip: the level rounds to the nearest integer
    for n, fn in VFNS.items():
        d = gdraw('vs_k', 'fs_vl', VPTS, 4, prim=0, vtextures=[tex.get(n, t2d)], vsampler=smp)
        if n == 'lod-attr':
            del d['verts']
            d.update(vdesc=[{'fmt': 31, 'offset': 0}], stride=16, vbytes=VPTS)
        if n == 'lod-uniform':
            d['vconst'] = [{'idx': 2, 'data': f4(2.0)}]
        out.append(('vtxlod-vs-' + n, 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[d])], 16, 16,
                                                    src=VHEAD + fn + '\n', readback='full')))
    kt = {'3d-lod': dict(t2d, type=7, depth3d=16), '3d-read-lod': dict(t2d, type=7, depth3d=16), '2darray-lod': dict(t2d, type=3, arr=4)}
    for n, (tt, extra, body) in KFNS.items():
        spec = {'src': KTEX % (tt, extra, body), 'bufs': [{'len': 16 * 16}],
                'textures': [dict(kt.get(n, t2d), idx=0, noread=True)], 'samplers': [dict(smp, idx=0)],
                'passes': [[{'fn': 'k', 'grid': [1, 1, 1], 'tg': [16, 1, 1]}]]}
        if n == 'lod-buf':
            spec['bufs'].append({'len': 64, 'init': f4(*[float(i * 3 % 5) for i in range(16)])})
        if n == 'lod-uniform':
            spec['bytes'] = [{'idx': 1, 'data': f4(2.0)}]
        out.append(('vtxlod-cs-' + n, 'compute', spec))
    # 2026-11-27, same session: other forms our encoder lacks (re/A8-GPU-MODEL.md section 8 / 12)
    # compare-and-swap (ssbo.atomic.compswap): the old value per thread into r[]
    cas = ('kernel void k(device atomic_uint *o [[buffer(0)]], device uint *r [[buffer(1)]], uint i [[thread_position_in_grid]]) {\n'
           '    uint e = i; bool ok = atomic_compare_exchange_weak_explicit(&o[i & 3], &e, i + 100u, memory_order_relaxed, memory_order_relaxed);\n'
           '    r[i] = e | (ok ? 0x80000000u : 0u); }')
    out.append(('xtra-cs-cas', 'compute', {'src': cas, 'bufs': [{'len': 64, 'init': u32s([0, 1, 2, 3] * 4)}, {'len': 64}],
                                           'passes': [[{'fn': 'k', 'grid': [1, 1, 1], 'tg': [16, 1, 1]}]]}))
    # threadgroup memory at computed addresses (the mbyp-form refusals; our shared-memory address was ignored)
    tg = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]]) {\n'
          '    t[(l * 7u) & 15u] = l + 0x100u; threadgroup_barrier(mem_flags::mem_threadgroup); o[l] = t[(l * 3u) & 15u]; }')
    out.append(('xtra-cs-tgaddr', 'compute', {'src': tg, 'bufs': [{'len': 64}], 'tgmem': [{'idx': 0, 'len': 64}],
                                              'passes': [[{'fn': 'k', 'grid': [1, 1, 1], 'tg': [16, 1, 1]}]]}))
    # a fragment shader reading a 4 KiB constant buffer at a per-pixel index (more than the 256 shareds: Apple must load)
    fsrc = VHEAD + ('vertex VL vs_q(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { VL o; o.pos = v[vid]; o.col = 0; o.ps = 1; return o; }\n'
                    'fragment float4 fs_k(VL in [[stage_in]], constant float4 *c [[buffer(0)]]) {\n'
                    '    return c[(uint(in.pos.x) * 16u + uint(in.pos.y)) & 255u]; }\n')
    cvals = []
    for i in range(256):
        cvals += [i / 255.0, (255 - i) / 255.0, (i % 16) / 15.0, 1.0]
    d = gdraw('vs_q', 'fs_k', QUAD, 6)
    d['fbytes'] = f4(*cvals)
    out.append(('xtra-fs-cbuf-dyn', 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[d])], 16, 16, src=fsrc, readback='full')))
    # 2026-11-28: forms the encoder guesses or lacks (re/HANDOFF-GPU.md, 2026-11-28 open list)
    # a fragment function storing to a device buffer at the pixel index (our bank-1 guess hung the GPU)
    fst = VHEAD + ('vertex VL vs_q(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { VL o; o.pos = v[vid]; o.col = 0; o.ps = 1; return o; }\n'
                   'fragment float4 fs_st(VL in [[stage_in]], device uint *o [[buffer(1)]]) {\n'
                   '    uint i = uint(in.pos.y) * 16u + uint(in.pos.x); o[i] = 0x1000u + i; o[256u + i] = i * 3u; return float4(0.5); }\n')
    d = gdraw('vs_q', 'fs_st', QUAD, 6)
    d['fbuf'] = {'name': 'fbuf', 'len': 2048, 'idx': 1}
    out.append(('xtra-fs-store', 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[d])], 16, 16, src=fst, readback='full')))
    # a fragment atomic add (GLES3.1 early_fragment_tests / atomic counters in fragment shaders)
    fat = VHEAD + ('vertex VL vs_q(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { VL o; o.pos = v[vid]; o.col = 0; o.ps = 1; return o; }\n'
                   'fragment float4 fs_at(VL in [[stage_in]], device atomic_uint *o [[buffer(1)]]) {\n'
                   '    uint old = atomic_fetch_add_explicit(&o[uint(in.pos.x) & 7u], 1u, memory_order_relaxed);\n'
                   '    return float4(float(old & 255u) / 255.0, 0, 0, 1); }\n')
    d = gdraw('vs_q', 'fs_at', QUAD, 6)
    d['fbuf'] = {'name': 'fbuf', 'len': 64, 'idx': 1}
    out.append(('xtra-fs-atomic', 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[d])], 16, 16, src=fat, readback='full')))
    # threadgroup barriers past one SIMD group (pco's usclib barrier needs mutexes: refused): 64 and 128 threads
    for n in (64, 128):
        bar = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]]) {\n'
               '    t[l] = l * 5u + 1u; threadgroup_barrier(mem_flags::mem_threadgroup); o[l] = t[(l + %du) %% %du]; }' % (n // 2 + 3, n))
        out.append(('xtra-cs-barrier%d' % n, 'compute', {'src': bar, 'bufs': [{'len': 4 * n}], 'tgmem': [{'idx': 0, 'len': 4 * n}],
                                                       'passes': [[{'fn': 'k', 'grid': [1, 1, 1], 'tg': [n, 1, 1]}]]}))
    # texture forms for native 3D / cube / gather / gradients / depth compare, and a vertex constant buffer read at a
    # per-vertex index (phase B adds their texture and sampler states)
    QH = ('struct QV { float4 pos [[position]]; float2 uv; };\n'
          'vertex QV vs_qq(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { QV o; o.pos = v[vid]; o.uv = v[vid].xy * 0.5 + 0.5; return o; }\n')
    FX = {
        '3dmip': ('texture3d<float>', 'return t.sample(s, float3(in.uv * 8.0, 0.5));', dict(t2d, type=7, depth3d=16), {'mip': 2, 'linear': 1}),
        'cubemip': ('texturecube<float>', 'return t.sample(s, float3(in.uv * 16.0 - 8.0, 1.0));', dict(t2d, type=5), {'mip': 2, 'linear': 1}),
        'gather': ('texture2d<float>', 'return t.gather(s, in.uv);', t2d, {}),
        'grad': ('texture2d<float>', 'return t.sample(s, in.uv, gradient2d(float2(0.25, 0.0), float2(0.0, 0.25)));', t2d, {'mip': 2}),
        'cmp': ('depth2d<float>', 'return float4(t.sample_compare(s, in.uv, 0.5));', {'fmt': 252, 'w': 16, 'h': 16, 'usage': 1},
                {'cmp': 1, 'linear': 1}),
    }
    for n, (tt, body, tx, sm) in FX.items():
        src = QH + 'fragment float4 fs_x(QV in [[stage_in]], %s t [[texture(0)]], sampler s [[sampler(0)]]) { %s }\n' % (tt, body)
        d = gdraw('vs_qq', 'fs_x', QUAD, 6, textures=[dict(tx, idx=0)], sampler=sm)
        out.append(('xtra-fs-' + n, 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[d])], 16, 16, src=src, readback='full')))
    vsrc = VHEAD + ('vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], constant float4 *c [[buffer(2)]]) {\n'
                    '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = c[(vid * 77u) & 255u]; return o; }\n')
    d = gdraw('vs_k', 'fs_vl', VPTS, 4, prim=0)
    d['vconst'] = [{'idx': 2, 'data': f4(*cvals)}]
    out.append(('xtra-vs-cbuf-dyn', 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[d])], 16, 16, src=vsrc, readback='full')))
    # a scene that overflows the parameter buffer (PB growth / partial renders on iOS): 300000 tiny triangles over a
    # 256 x 256 target, each instance at its own spot, every tile with thousands of primitives
    dsrc = VHEAD + ('vertex VL vs_d(uint vid [[vertex_id]], uint iid [[instance_id]]) {\n'
                    '    float2 c = float2(iid % 547u, (iid / 547u) % 548u) / 273.5 - 1.0;\n'
                    '    float2 o = float2(vid == 1u ? 0.006 : 0.0, vid == 2u ? 0.006 : 0.0);\n'
                    '    VL r; r.pos = float4(c + o, (iid % 97u) / 97.0, 1); r.ps = 1.0;\n'
                    '    r.col = float4((iid & 255u) / 255.0, ((iid >> 8) & 255u) / 255.0, 0.5, 1); return r; }\n')
    d = gdraw('vs_d', 'fs_vl', TRI, 3, instances=300000)
    out.append(('xtra-dense-300k', 'gfx', gspec([gpass([gcol('rgba8', (0, 0, 0, 1))], draws=[d])], 256, 256, src=dsrc,
                                                 readback='hash')))
    return out

# ---------------- the 2026-11-30 capture list (re/IOS-CAPTURE-NEXT.md): gpugfx.py --set cap1130 ----------------
# One Metal source per case (a function the compiler rejects costs only its own case). Compute kernels are all named
# 'k' (gpugfx.py saves their pipeinfo by that name); buffers bind in list order (runk: bufs[i] at index i).
# Case names: c30-<list item>-<variant>[-<threads>]. Every output holds one record per thread / pixel, so a capture
# can be checked against a value computed from the inputs below.
# NEEDS APP SUPPORT marks cases that use spec keys gpusession.js does not implement yet (see the comment at each one).
QH30 = ('struct QV { float4 pos [[position]]; float2 uv; };\n'
        'vertex QV vs_qq(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { QV o; o.pos = v[vid]; o.uv = v[vid].xy * 0.5 + 0.5; return o; }\n')
VQ30 = VHEAD + 'vertex VL vs_q(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { VL o; o.pos = v[vid]; o.col = 0; o.ps = 1; return o; }\n'
# two triangles sharing the diagonal (0.6, -0.7) - (-0.6, 0.7), neither covering a whole pixel row: edge coverage
DIAG_A = f4(-0.7, -0.6, 0, 1, 0.6, -0.7, 0, 1, -0.6, 0.7, 0, 1)
DIAG_B = f4(0.6, -0.7, 0, 1, 0.7, 0.6, 0, 1, -0.6, 0.7, 0, 1)
TCOL8 = [0xff000000 | (k * 0x25) << 16 | (0xff - k * 0x20) << 8 | (k * 0x11 + 0x10) for k in range(8)]	# rgba8 u32 per texture

def ccase(src, bufs, tg, grid=(1, 1, 1), **k):
    """a one-dispatch compute spec (kernel 'k')"""
    return dict({'src': src, 'bufs': bufs, 'passes': [[{'fn': 'k', 'grid': list(grid), 'tg': list(tg) if isinstance(tg, (list, tuple)) else [tg, 1, 1]}]]}, **k)

def fcase(src, draws, w=16, h=16, colors=None, samples=None, readback='full'):
    """one render pass of draws into rgba8 (or colors), read back whole"""
    p = gpass(colors or [gcol('rgba8', (0, 0, 0, 0))], draws=draws)
    if samples:
        p['samples'] = samples
    return gspec([p], w, h, src=src, readback=readback)

def cap1130_cases():
    """(name, 'gfx' | 'compute', spec) for gpugfx.py --set cap1130 (re/IOS-CAPTURE-NEXT.md, re-derived 2026-11-30)"""
    out = []
    G = lambda n, s: out.append(('c30-' + n, 'gfx', s))
    C = lambda n, s: out.append(('c30-' + n, 'compute', s))
    # ---- 0. the 2026-11-28 cases no session has run yet (the 11-27 session predates them): original names ----
    keep = ('xtra-fs-store', 'xtra-fs-atomic', 'xtra-cs-barrier64', 'xtra-cs-barrier128')
    out += [c for c in vtxlod_cases() if c[0] in keep]

    # ---- A1. fragment memory stores: device buffer (1/2/4 components, 32 and 16 bit), texture write, discard ----
    FST = {	# name: (pointer type, body; i = the pixel index y * 16 + x, 256 pixels)
        'buf1': ('uint', 'o[i] = 0x1000u + i;'),
        'buf2': ('uint2', 'o[i] = uint2(0x1000u + i, i * 3u);'),
        'buf4': ('uint4', 'o[i] = uint4(i, i * 3u, 0x1000u + i, ~i);'),
        'buf4f': ('float4', 'o[i] = float4(in.pos.xy, 0.25, 1.0);'),
        'buf1-u16': ('ushort', 'o[i] = ushort(0x100u + i);'),
        'buf2-u16': ('ushort2', 'o[i] = ushort2(0x100u + i, i ^ 0x55u);'),
        'buf1-discard': ('uint', 'if ((i & 3u) == 1u) discard_fragment(); o[i] = 0x2000u + i;'),	# before the store
        'buf4-discard': ('uint4', 'if (((i >> 4) ^ i) & 1u) discard_fragment(); o[i] = uint4(i, 1u, 2u, 3u);'),
        'buf1-after-discard': ('uint', 'o[i] = 0x3000u + i; if ((i & 3u) == 2u) discard_fragment();'),	# store, then discard
    }
    for n, (pt, body) in FST.items():
        src = VQ30 + ('fragment float4 fs_st(VL in [[stage_in]], device %s *o [[buffer(1)]]) {\n'
                      '    uint i = uint(in.pos.y) * 16u + uint(in.pos.x); %s return float4(0.5); }\n' % (pt, body))
        d = gdraw('vs_q', 'fs_st', QUAD, 6)
        d['fbuf'] = {'name': 'fbuf', 'len': 256 * 16, 'idx': 1, 'init': 'ee' * (256 * 16)}	# 0xee: not written
        G('a1-fs-' + n, fcase(src, [d]))
    # texture2d.write from a fragment function: texel (x, y) = (x / 15, y / 15, 0.5, 1) [, discarded where (x ^ y) & 1]
    TW = 'fragment float4 fs_tw(QV in [[stage_in]], texture2d<float, access::write> w [[texture(0)]]) {\n    uint2 p = uint2(in.pos.xy); %s\n    w.write(float4(p.x / 15.0, p.y / 15.0, 0.5, 1.0), p); return float4(0.25); }\n'
    for n, pre in (('texwrite', ''), ('texwrite-discard', 'if ((p.x ^ p.y) & 1u) discard_fragment();')):
        # read back: pass 0 only clears p0c0 (rgba8 16x16), pass 1 writes into it from the fragment function and
        # gpusession.js reads every named texture at the end. p0c0 is made with usage 5 (no MTLTextureUsageShaderWrite):
        # Metal without the validation layer should still run it; if not, the -fresh variant still captures the program.
        s = gspec([gpass([gcol('rgba8', (0, 0, 0, 0))]),
                   gpass([gcol('rgba8', (0, 0, 0, 0))], draws=[gdraw('vs_qq', 'fs_tw', QUAD, 6, textures=[{'from': 'p0c0', 'idx': 0}])])],
                  16, 16, src=QH30 + TW % pre, readback='full')
        G('a1-fs-' + n, s)
    G('a1-fs-texwrite-fresh', fcase(QH30 + TW % '', [gdraw('vs_qq', 'fs_tw', QUAD, 6,
                                                         textures=[{'fmt': 70, 'w': 16, 'h': 16, 'usage': 3, 'idx': 0}])]))	# program only (not read back)
    # outputs wider than 128 bits per pixel (tile buffers in pco). Metal's A8 (iOS family 2) limit is 256 bits per
    # pixel, so 2 x RGBA32 is legal; 3 x RGBA32F (384 bits) should be refused by newRenderPipelineState: that case
    # records Apple's limit. MTLPixelFormat RGBA32Uint 123, RGBA32Float 125, RGBA16Float 115.
    R32F, R32U, R16F = (lambda: {'fmt': 125, 'bpp': 16, 'clear': [0, 0, 0, 0]}), (lambda: {'fmt': 123, 'bpp': 16, 'clear': [0, 0, 0, 0]}), (lambda: gcol('rgba16f', (0, 0, 0, 0)))
    WIDE = {
        '2x32f': ([R32F(), R32F()], 'float4 a [[color(0)]]; float4 b [[color(1)]];', 'm.a = float4(in.pos.xy, in.uv); m.b = float4(in.uv * 3.0, 1.0, 2.0);'),
        '2x32u': ([R32U(), R32U()], 'uint4 a [[color(0)]]; uint4 b [[color(1)]];', 'uint2 p = uint2(in.pos.xy); m.a = uint4(p, p.x * p.y, 0xa5a5a5a5u); m.b = uint4(~p, p.x ^ p.y, 0x12345678u);'),
        '32f-32u': ([R32F(), R32U()], 'float4 a [[color(0)]]; uint4 b [[color(1)]];', 'm.a = float4(in.uv, 0.5, 1.0); m.b = uint4(uint2(in.pos.xy), 7u, 9u);'),
        '4x16f': ([R16F(), R16F(), R16F(), R16F()], 'half4 a [[color(0)]]; half4 b [[color(1)]]; half4 c [[color(2)]]; half4 d [[color(3)]];',
                  'm.a = half4(half2(in.uv), 0.5h, 1.0h); m.b = m.a.yxwz; m.c = m.a * 2.0h; m.d = half4(1.0h) - m.a;'),
        '3x32f': ([R32F(), R32F(), R32F()], 'float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]];',
                  'm.a = float4(in.pos.xy, in.uv); m.b = m.a.wzyx; m.c = m.a * 2.0;'),	# 384 bits: expected refusal on A8
    }
    for n, (cols, mem, body) in WIDE.items():
        src = QH30 + 'struct MW { %s };\nfragment MW fs_w(QV in [[stage_in]]) { MW m; %s return m; }\n' % (mem, body)
        G('a1-fs-wide-' + n, fcase(src, [gdraw('vs_qq', 'fs_w', QUAD, 6)], colors=cols))

    # ---- A2. atomics from a vertex function (the fragment form is xtra-fs-atomic) ----
    # d['vbuf'] = {name, len, idx}: a device buffer bound with setVertexBuffer, read back by name (gpusession.js).
    # Expected (4 points, one vertex each): c[k] = k + 1 for k < 4, c[4] = 4, each point's red = old c[4] / 255.
    VAT = {
        'add': 'uint old = atomic_fetch_add_explicit(&c[4], 1u, memory_order_relaxed); atomic_fetch_add_explicit(&c[vid & 3u], vid + 1u, memory_order_relaxed);',
        'max': 'uint old = atomic_fetch_max_explicit(&c[4], vid * 10u + 1u, memory_order_relaxed);',
        'xchg': 'uint old = atomic_exchange_explicit(&c[vid & 3u], vid + 0x100u, memory_order_relaxed);',
    }
    for n, body in VAT.items():
        src = VHEAD + ('vertex VL vs_at(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], device atomic_uint *c [[buffer(2)]]) {\n'
                       '    %s\n    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = float4(float(old & 255u) / 255.0, 0, 0, 1); return o; }\n' % body)
        d = gdraw('vs_at', 'fs_vl', VPTS, 4, prim=0)
        d['vbuf'] = {'name': 'vbuf', 'len': 64, 'idx': 2}
        G('a2-vs-atomic-' + n, fcase(src, [d]))

    # ---- A3. threadgroup barriers past one SIMD group: 32 and 256 (16 / 64 / 128 exist), and a tree reduction ----
    for n in (32, 256):
        bar = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]]) {\n'
               '    t[l] = l * 5u + 1u; threadgroup_barrier(mem_flags::mem_threadgroup); o[l] = t[(l + %du) %% %du]; }' % (n // 2 + 3, n))
        C('a3-barrier-%d' % n, ccase(bar, [{'len': 4 * n}], n, tgmem=[{'idx': 0, 'len': 4 * n}]))
    # sum over the group, a barrier in a loop: o[l] = t[l] after each step's partial sums; o[0] = n (n + 1) / 2
    red = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]],\n'
           '              uint n [[threads_per_threadgroup]]) {\n'
           '    t[l] = l + 1u; threadgroup_barrier(mem_flags::mem_threadgroup);\n'
           '    for (uint s = n >> 1; s > 0u; s >>= 1) { if (l < s) t[l] += t[l + s]; threadgroup_barrier(mem_flags::mem_threadgroup); }\n'
           '    o[l] = t[l]; }')
    for n in (64, 256):
        C('a3-reduce-%d' % n, ccase(red, [{'len': 4 * n}], n, tgmem=[{'idx': 0, 'len': 4 * n}]))

    # ---- A4. threadgroup atomics (pco 'mutex'): add / min / max / exchange / compare_exchange at 16..256 threads ----
    # t[0..3] initialised by threads 0..3, barrier, one atomic per thread on t[l & 3], barrier, the finals.
    # o[l] = the old value thread l saw (order-dependent except for cmpxchg's success bit), o[n + j] = final t[j]:
    #   add: sum of (l + 1) over l = j mod 4; min / max: min / max of (l * 37 + 11) % 1000 over l = j mod 4;
    #   xchg: some l = j mod 4 (the old values form one chain per slot); cmpxchg: exactly one success per slot.
    TGA = {
        'add': ('0u', 'o[l] = atomic_fetch_add_explicit(&t[l & 3u], l + 1u, memory_order_relaxed);'),
        'min': ('0xffffffffu', 'o[l] = atomic_fetch_min_explicit(&t[l & 3u], (l * 37u + 11u) % 1000u, memory_order_relaxed);'),
        'max': ('0u', 'o[l] = atomic_fetch_max_explicit(&t[l & 3u], (l * 37u + 11u) % 1000u, memory_order_relaxed);'),
        'xchg': ('0x5a5au', 'o[l] = atomic_exchange_explicit(&t[l & 3u], l, memory_order_relaxed);'),
        'cmpxchg': ('0u', 'uint e = 0u; bool ok = atomic_compare_exchange_weak_explicit(&t[l & 3u], &e, l + 100u, memory_order_relaxed, memory_order_relaxed);\n'
                          '    o[l] = e | (ok ? 0x80000000u : 0u);'),
    }
    for op, (init, body) in TGA.items():
        src = ('kernel void k(device uint *o [[buffer(0)]], threadgroup atomic_uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]],\n'
               '              uint n [[threads_per_threadgroup]]) {\n'
               '    if (l < 4u) atomic_store_explicit(&t[l], %s, memory_order_relaxed);\n'
               '    threadgroup_barrier(mem_flags::mem_threadgroup);\n    %s\n'
               '    threadgroup_barrier(mem_flags::mem_threadgroup);\n'
               '    if (l < 4u) o[n + l] = atomic_load_explicit(&t[l], memory_order_relaxed); }' % (init, body))
        for n in ((16, 32, 64, 128, 256) if op == 'add' else (32, 64, 128)):
            C('a4-tgatomic-%s-%d' % (op, n), ccase(src, [{'len': 4 * (n + 4)}], n, tgmem=[{'idx': 0, 'len': 16}]))

    # ---- A5. array<texture2d<float>, 8> + array<sampler, 8>, indexed uniformly and per thread / pixel ----
    # texture k is solid TCOL8[k] (one level), so every result names the texture read; samplers alternate nearest /
    # linear and address modes (no effect on a solid texture, distinct sampler words)
    t8 = [{'fmt': 70, 'w': 4, 'h': 4, 'usage': 1, 'levels': [TCOL8[k]], 'idx': k} for k in range(8)]
    s8 = [dict({'idx': k}, **({'linear': 1} if k & 1 else {}), **({'repeat': 1} if k & 2 else {})) for k in range(8)]
    KA = {	# name: (extra params, texture index, sampler index or None (read))
        'unif': ('constant uint &u [[buffer(1)]], ', 'u', '(u + 3u) & 7u'),	# u = 5: texture 5, sampler 0
        'tid': ('', 'i & 7u', '(i >> 3) & 7u'),
        'buf': ('device const uint *ix [[buffer(1)]], ', 'ix[i] & 7u', '(ix[i] >> 3) & 7u'),
        'tid-read': ('', 'i & 7u', None),
    }
    for n, (extra, ti, si) in KA.items():
        samp = ', array<sampler, 8> s [[sampler(0)]]' if si else ''
        expr = 't[%s].sample(s[%s], float2(0.5))' % (ti, si) if si else 't[%s].read(uint2(i & 3u, 0))' % ti
        src = 'kernel void k(array<texture2d<float>, 8> t [[texture(0)]]%s, device float4 *o [[buffer(0)]], %suint i [[thread_position_in_grid]]) {\n    o[i] = %s; }' % (samp, extra, expr)
        sp = ccase(src, [{'len': 32 * 16}], 32, textures=[dict(x, noread=True) for x in t8], samplers=s8 if si else [])
        if n == 'unif':
            sp['bytes'] = [{'idx': 1, 'data': u32s([5])}]
        if n == 'buf':
            sp['bufs'].append({'len': 128, 'init': u32s([(i * 13 + 5) & 63 for i in range(32)])})
        C('a5-cs-texarr-' + n, sp)
    FA5 = {	# fragment: uniform from setFragmentBytes(0), per pixel from the position
        'unif': ('constant uint &u [[buffer(0)]], ', 'u', '(u + 3u) & 7u'),
        'pix': ('', 'uint(in.pos.x) & 7u', 'uint(in.pos.y) & 7u'),
        'pix-read': ('', 'uint(in.pos.x + in.pos.y) & 7u', None),
    }
    for n, (extra, ti, si) in FA5.items():
        samp = ', array<sampler, 8> s [[sampler(0)]]' if si else ''
        expr = 't[%s].sample(s[%s], in.uv)' % (ti, si) if si else 't[%s].read(uint2(1, 2))' % ti
        src = QH30 + 'fragment float4 fs_x(QV in [[stage_in]], %sarray<texture2d<float>, 8> t [[texture(0)]]%s) { return %s; }\n' % (extra, samp, expr)
        d = gdraw('vs_qq', 'fs_x', QUAD, 6, textures=[dict(x) for x in t8], samplers=s8)
        if n == 'unif':
            d['fbytes'] = u32s([5])
        G('a5-fs-texarr-' + n, fcase(src, [d]))

    # ---- A7. register pressure past the register file: Apple's spill / scratch form ----
    # 'live': 64 float4 values live across a data-dependent loop; 'array': float4 r[64] indexed by data (stack).
    # a[k] = (k, k + 0.5, -k, 1) / 64, ix[i] = (i * 7 + 3) & 63; o[i] = one float4 per thread.
    nv = 64
    live = ['    float4 v%d = a[(i + %du) & 63u];' % (k, k) for k in range(nv)]
    step = ['        v%d = v%d * 0.5 + v%d * 0.25 + float(j & 7u) * 0.001;' % (k, k, (k + 1) % nv) for k in range(nv)]
    total = ' + '.join('v%d * %d.0' % (k, k + 1) for k in range(nv))
    LIVE = ('kernel void k(device const float4 *a [[buffer(0)]], device const uint *ix [[buffer(1)]], device float4 *o [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n'
            + '\n'.join(live) + '\n    uint j = ix[i & 63u];\n    for (uint s = 0u; s < (j & 3u) + 2u; s++) {\n' + '\n'.join(step)
            + '\n        j = j * 5u + 1u;\n    }\n    o[i] = ' + total + '; }')
    ARR = ('kernel void k(device const float4 *a [[buffer(0)]], device const uint *ix [[buffer(1)]], device float4 *o [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n'
           '    float4 r[64]; for (uint k = 0u; k < 64u; k++) r[k] = a[(i + k) & 63u];\n'
           '    uint j = ix[i & 63u];\n'
           '    for (uint s = 0u; s < 16u; s++) { j = (j * 5u + 1u) & 63u; r[j] = r[j] * 0.5 + r[(j + 7u) & 63u]; }\n'
           '    float4 t = float4(0.0); for (uint k = 0u; k < 64u; k++) t += r[k] * float(k + 1u); o[i] = t + r[j]; }')
    abuf = f4(*[x for k in range(64) for x in (k / 64.0, (k + 0.5) / 64.0, -k / 64.0, 1 / 64.0)])
    ibuf = u32s([(i * 7 + 3) & 63 for i in range(64)])
    for n, src in (('live', LIVE), ('array', ARR)):
        for th in (1, 64):
            C('a7-spill-%s-%d' % (n, th), ccase(src, [{'len': 1024, 'init': abuf}, {'len': 256, 'init': ibuf}, {'len': 16 * 64}], th))
    # the same pressure in a fragment function (a from setFragmentBytes, 1 KiB; ix from the pixel): rgba32f target
    FLIVE = (QH30 + 'fragment float4 fs_sp(QV in [[stage_in]], constant float4 *a [[buffer(0)]]) {\n    uint i = uint(in.pos.y) * 16u + uint(in.pos.x);\n'
             + '\n'.join(live) + '\n    uint j = (i * 7u + 3u) & 63u;\n    for (uint s = 0u; s < (j & 3u) + 2u; s++) {\n' + '\n'.join(step)
             + '\n        j = j * 5u + 1u;\n    }\n    return ' + total + '; }\n')
    d = gdraw('vs_qq', 'fs_sp', QUAD, 6)
    d['fbytes'] = abuf
    G('a7-fs-spill-live', fcase(FLIVE, [d], colors=[{'fmt': 125, 'bpp': 16, 'clear': [0, 0, 0, 0]}]))

    # ---- A8. cube shadow compare (depthcube<float>). Cube arrays (texturecube_array / depthcube_array) need iOS
    # GPU family 4 (A11): not on the A8, not captured. texturecube has no sample_compare in MSL (only depthcube).
    # The depth cube is not initialised (no depth upload path in gpusession.js): the program is what counts. The
    # direction points at the +X face (face 0).
    dcube = {'fmt': 252, 'w': 16, 'h': 16, 'usage': 1, 'type': 5, 'idx': 0}
    CMP = {
        'cube': ('depthcube<float>', 't.sample_compare(s, float3(1.0, in.uv * 2.0 - 1.0), 0.5)', dcube),
        'cube-lod0': ('depthcube<float>', 't.sample_compare(s, float3(1.0, in.uv * 2.0 - 1.0), 0.5, level(0))', dcube),
        'cube-dref': ('depthcube<float>', 't.sample_compare(s, float3(1.0, in.uv * 2.0 - 1.0), in.uv.x)', dcube),	# per-pixel reference
        '2d-lod0': ('depth2d<float>', 't.sample_compare(s, in.uv, 0.5, level(0))', {'fmt': 252, 'w': 16, 'h': 16, 'usage': 1, 'idx': 0}),	# the 2D reference of the level form
    }
    for n, (tt, expr, tx) in CMP.items():
        src = QH30 + 'fragment float4 fs_x(QV in [[stage_in]], %s t [[texture(0)]], sampler s [[sampler(0)]]) { return float4(%s); }\n' % (tt, expr)
        G('a8-fs-cmp-' + n, fcase(src, [gdraw('vs_qq', 'fs_x', QUAD, 6, textures=[tx], sampler={'cmp': 1, 'linear': 1})]))

    # ---- A9. select in compute (and vertex): o[i] = (a[i] OP b[i]) ? x[i] : y[i] ----
    # a[k] = (k * 7) % 11 - 5, b[k] = (k * 3) % 11 - 5 (equal for k = 0, 11, 22, ...; unsigned: without the -5),
    # x[k] = 100 + k, y[k] = 200 + k
    def tv(t, which):
        fmt, bits, signed, flt = TYPES[t]
        if which == 'a':
            v = [(k * 7) % 11 - (5 if signed else 0) for k in range(64)]
        elif which == 'b':
            v = [(k * 3) % 11 - (5 if signed else 0) for k in range(64)]
        else:
            v = [(100 if which == 'x' else 200) + k for k in range(64)]
        if flt:
            v = [float(e) for e in v]
        return struct.pack('<64' + fmt, *v).hex()
    SELT = [('float', 'float'), ('int', 'int'), ('uint', 'uint'), ('half', 'half'), ('short', 'short'), ('ushort', 'ushort'),
            ('float', 'int'), ('int', 'float'), ('uint', 'float')]
    for t, r in SELT:
        for opn, op in (('lt', '<'), ('ge', '>='), ('eq', '==')):
            src = ('#define T %s\n#define R %s\nkernel void k(device const T *a [[buffer(0)]], device const T *b [[buffer(1)]], device const R *x [[buffer(2)]],\n'
                   '    device const R *y [[buffer(3)]], device R *o [[buffer(4)]], uint i [[thread_position_in_grid]]) { o[i] = (a[i] %s b[i]) ? x[i] : y[i]; }' % (t, r, op))
            sizes = (32, 64) if t == r and t in ('float', 'int', 'uint') else (32,)
            for th in sizes:
                bufs = [{'len': 256, 'init': tv(t, 'a').ljust(512, '0')}, {'len': 256, 'init': tv(t, 'b').ljust(512, '0')},
                        {'len': 256, 'init': tv(r, 'x').ljust(512, '0')}, {'len': 256, 'init': tv(r, 'y').ljust(512, '0')}, {'len': 256}]
                C('a9-sel-%s-%s%s-%d' % (opn, t, '' if t == r else '-' + r, th), ccase(src, bufs, th))
    for t in ('float', 'int'):	# the select() builtin: o[i] = select(y, x, a < b) (same values as lt)
        src = ('#define T %s\nkernel void k(device const T *a [[buffer(0)]], device const T *b [[buffer(1)]], device const T *x [[buffer(2)]],\n'
               '    device const T *y [[buffer(3)]], device T *o [[buffer(4)]], uint i [[thread_position_in_grid]]) { o[i] = select(y[i], x[i], a[i] < b[i]); }' % t)
        bufs = [{'len': 256, 'init': tv(t, w).ljust(512, '0')} for w in 'abxy'] + [{'len': 256}]
        C('a9-selbuiltin-%s-32' % t, ccase(src, bufs, 32))
    # vertex select: 4 points (VPTS, z = vid), colour = cond ? red : green; float: only vid 2 red, int: only vid 3 red
    for n, cond in (('float', 'v[vid].x < v[vid].y'), ('int', 'int(vid) * 3 - 4 >= int(v[vid].z) + 1')):
        src = VHEAD + ('vertex VL vs_s(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) {\n'
                       '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = (%s) ? float4(1, 0, 0, 1) : float4(0, 1, 0, 1); return o; }\n' % cond)
        G('a9-vs-sel-' + n, fcase(src, [gdraw('vs_s', 'fs_vl', VPTS, 4, prim=0)]))

    # ---- census 2026-11-30 (a) 'ld': device / constant loads at computed addresses, 1/2/4 components, 8/16/32 bit ----
    # a = 4 KiB, u32 word k = 0xa5000000 | k (bytes / halves follow from that); o: one record per thread
    LD = {	# name: (a type, a address space, out type, body)
        'u32': ('uint', 'device', 'uint', 'o[i] = a[(i * 7u + 3u) & 1023u];'),
        'u32x2': ('uint2', 'device', 'uint2', 'o[i] = a[(i * 5u + 1u) & 511u];'),
        'u32x4': ('uint4', 'device', 'uint4', 'o[i] = a[(i * 3u + 2u) & 255u];'),
        'u16': ('ushort', 'device', 'uint', 'o[i] = uint(a[(i * 3u + 1u) & 2047u]);'),
        'u16x2': ('ushort2', 'device', 'uint2', 'o[i] = uint2(a[(i * 5u + 3u) & 1023u]);'),
        'u16x4': ('ushort4', 'device', 'uint4', 'o[i] = uint4(a[(i * 9u + 1u) & 511u]);'),
        'u8': ('uchar', 'device', 'uint', 'o[i] = uint(a[(i * 5u + 2u) & 4095u]);'),
        'u8x4': ('uchar4', 'device', 'uint4', 'o[i] = uint4(a[(i * 7u + 1u) & 1023u]);'),
        'h4': ('half4', 'device', 'float4', 'o[i] = float4(a[(i * 3u) & 511u]);'),
        'const-u32x4': ('uint4', 'constant', 'uint4', 'o[i] = a[(i * 11u + 5u) & 255u];'),
        'const-u32': ('uint', 'constant', 'uint', 'o[i] = a[(i * 13u) & 1023u];'),
    }
    apat = u32s([0xa5000000 | k for k in range(1024)])
    for n, (at, sp, ot, body) in LD.items():
        src = 'kernel void k(%s const %s *a [[buffer(0)]], device %s *o [[buffer(1)]], uint i [[thread_position_in_grid]]) { %s }' % (sp, at, ot, body)
        for th in (32, 256):
            C('ld-%s-%d' % (n, th), ccase(src, [{'len': 4096, 'init': apat}, {'len': 256 * 16}], th))
    # a base offset from a uniform plus the thread id (setBytes 2 = 100): o[i] = a[100 + i]
    src = 'kernel void k(device const uint *a [[buffer(0)]], device uint *o [[buffer(1)]], constant uint &b [[buffer(2)]], uint i [[thread_position_in_grid]]) { o[i] = a[b + i]; }'
    C('ld-u32-unifoff-32', ccase(src, [{'len': 4096, 'init': apat}, {'len': 128}], 32, bytes=[{'idx': 2, 'data': u32s([100])}]))

    # ---- census (b) 'logical' in compute: uint4 / bool4 / ushort4 bit and logic ops, bit counts ----
    # a[k] = IA-like words, b[k] = IB-like words (u32, 4 per thread); p = x > y, q = (x & 1) != 0
    LG = {
        'and': 'x & y', 'or': 'x | y', 'xor': 'x ^ y', 'not': '~x',
        'band': 'uint4(p && q)', 'bor': 'uint4(p || q)', 'bxor': 'uint4(p != q)', 'bnot': 'uint4(!p)',
        'any-all': 'uint4(any(p), all(q), any(p && q), all(p || q))',
        'popcount': 'popcount(x)', 'reverse_bits': 'reverse_bits(x)', 'clz': 'clz(x)', 'ctz': 'ctz(x)',
    }
    la = u32s([(IA[k % 16] * 0x01010101 + k * 0x9e3779b9) for k in range(128)])
    lb = u32s([(IB[k % 16] * 0x00ff00ff ^ k * 0x7f4a7c15) for k in range(128)])
    for n, e in LG.items():
        src = ('kernel void k(device const uint4 *a [[buffer(0)]], device const uint4 *b [[buffer(1)]], device uint4 *o [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n'
               '    uint4 x = a[i], y = b[i]; bool4 p = x > y, q = (x & 1u) != 0u; o[i] = %s; }' % e)
        C('logic-%s-32' % n, ccase(src, [{'len': 512, 'init': la}, {'len': 512, 'init': lb}, {'len': 512}], 32))
    for n, e in (('and', 'x & y'), ('xor', 'x ^ ~y'), ('popcount', 'popcount(x)'), ('clz', 'clz(x)')):	# 16-bit lanes
        src = ('kernel void k(device const ushort4 *a [[buffer(0)]], device const ushort4 *b [[buffer(1)]], device ushort4 *o [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n'
               '    ushort4 x = a[i], y = b[i]; o[i] = %s; }' % e)
        C('logic-u16-%s-32' % n, ccase(src, [{'len': 512, 'init': la}, {'len': 512, 'init': lb}, {'len': 256}], 32))

    # ---- census (c) vertex 'pck.prog': vertex outputs packed to half / unorm8 / snorm8 / unorm16 ----
    # a full-screen quad, c = per-vertex colour from vid; the fragment unpacks and writes it (rgba8)
    PK = {	# name: (output members, vertex body, fragment expression)
        'half4': ('half4 h;', 'o.h = half4(c);', 'float4(in.h)'),
        'half2-float2': ('half2 h; float2 f;', 'o.h = half2(c.xy); o.f = c.zw;', 'float4(float2(in.h), in.f)'),
        'unorm4x8': ('uint p [[flat]];', 'o.p = pack_float_to_unorm4x8(c);', 'unpack_unorm4x8_to_float(in.p)'),
        'snorm4x8': ('uint p [[flat]];', 'o.p = pack_float_to_snorm4x8(c * 2.0 - 1.0);', 'unpack_snorm4x8_to_float(in.p) * 0.5 + 0.5'),
        'unorm2x16': ('uint p [[flat]]; uint q [[flat]];', 'o.p = pack_float_to_unorm2x16(c.xy); o.q = pack_float_to_unorm2x16(c.zw);',
                      'float4(unpack_unorm2x16_to_float(in.p), unpack_unorm2x16_to_float(in.q))'),
        'half4-flat': ('half4 h [[flat]];', 'o.h = half4(c);', 'float4(in.h)'),
    }
    for n, (mem, vb, fe) in PK.items():
        src = ('struct VPK { float4 pos [[position]]; %s };\n'
               'vertex VPK vs_pk(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) {\n'
               '    VPK o; o.pos = v[vid]; float4 c = float4(vid / 5.0, (5u - vid) / 5.0, (vid & 1u) ? 0.75 : 0.25, 1.0); %s return o; }\n'
               'fragment float4 fs_pk(VPK in [[stage_in]]) { return %s; }\n' % (mem, vb, fe))
        G('pck-vs-' + n, fcase(src, [gdraw('vs_pk', 'fs_pk', QUAD, 6)]))

    # ---- census (d) fragment control flow (exact r32u results: x = pixel x, y = pixel y) ----
    CF = {
        'ifelse-live': 'uint a = x * 3u + y, b = (y * 5u) ^ x; uint r; if ((x ^ y) & 1u) { r = a * b; } else { r = a + b * 7u; } return r + a - b;',
        'nested-if': 'uint r; if (x < 8u) { if (y < 8u) r = x + 1u; else r = y * 3u; } else { if ((x + y) & 1u) r = x * y; else r = 0x77u; } return r | (x << 16);',
        'loop-break': 'uint s = 0u, k = 0u; for (; k < 32u; k++) { s += k * (x + 1u); if (s > y * 40u + 7u) break; } return s | (k << 24);',
        'loop-continue': 'uint s = 0u; for (uint k = 0u; k < x + 4u; k++) { if ((k ^ y) & 1u) continue; s += k * k; } return s;',
        'while-dyn': 'uint v = (x << 4) | y, n = 0u; while (v > 1u) { v = (v & 1u) ? v * 3u + 1u : v >> 1; n++; if (n > 200u) break; } return n;',
        'switch': 'switch ((x + y) & 3u) { case 0u: return x; case 1u: return y * 2u; case 2u: return x * y; default: return 0xffu; }',
    }
    for n, body in CF.items():
        src = QH30 + 'fragment uint fs_cf(QV in [[stage_in]]) { uint x = uint(in.pos.x), y = uint(in.pos.y); %s }\n' % body
        G('cf-fs-' + n, fcase(src, [gdraw('vs_qq', 'fs_cf', QUAD, 6)], colors=[gcol('r32u', (0, 0, 0, 0))]))
    # float values live across a branch (rgba32f)
    src = QH30 + ('fragment float4 fs_cf(QV in [[stage_in]]) { float4 a = float4(in.uv, in.uv.x * in.uv.y, 1.0), b = a.wzyx * 2.0;\n'
                  '    if (in.pos.x < in.pos.y) { a = a * b + 0.5; } else { b = b - a; a = a.yxwz; } return a + b * 0.25; }\n')
    G('cf-fs-ifelse-float', fcase(src, [gdraw('vs_qq', 'fs_cf', QUAD, 6)], colors=[{'fmt': 125, 'bpp': 16, 'clear': [0, 0, 0, 0]}]))

    # ---- B1. texture2d_ms.read(coord, sample), samples 0..3 ----
    # Runs today on an uninitialised 4x texture (newtex: type 4, samples 4, private storage): the program is
    # captured, the values are undefined. The B6 cases below read a rendered 4x surface (values checkable).
    ms4 = {'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'type': 4, 'samples': 4, 'storage': 2, 'idx': 0}
    MSR = ('struct M4 { float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]]; float4 d [[color(3)]]; };\n'
           'fragment M4 fs_msr(QV in [[stage_in]], texture2d_ms<float> t [[texture(0)]]) { uint2 p = uint2(in.pos.xy); M4 m;\n'
           '    m.a = t.read(p, 0); m.b = t.read(p, 1); m.c = t.read(p, 2); m.d = t.read(p, 3); return m; }\n')
    rgba4 = lambda: [gcol('rgba8', (0, 0, 0, 0)) for _ in range(4)]
    G('b1-fs-msread-uninit', fcase(QH30 + MSR, [gdraw('vs_qq', 'fs_msr', QUAD, 6, textures=[ms4])], colors=rgba4()))
    src = QH30 + ('fragment float4 fs_msd(QV in [[stage_in]], texture2d_ms<float> t [[texture(0)]]) {\n'
                  '    uint2 p = uint2(in.pos.xy); return t.read(p, (p.x + p.y) & 3u) + float4(float(t.get_num_samples()) / 8.0); }\n')
    G('b1-fs-msread-dyn-uninit', fcase(src, [gdraw('vs_qq', 'fs_msd', QUAD, 6, textures=[ms4])]))
    src = ('kernel void k(texture2d_ms<float> t [[texture(0)]], device float4 *o [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {\n'
           '    uint b = (g.y * 4u + g.x) * 4u; for (uint s = 0u; s < 4u; s++) o[b + s] = t.read(g, s); }')
    C('b1-cs-msread-uninit', ccase(src, [{'len': 16 * 4 * 16}], (4, 4, 1), textures=[dict(ms4, noread=True)]))
    # NEEDS APP SUPPORT (compute on a rendered 4x surface): runk has no render pass and gfx has no compute dispatch,
    # so the compute read of a rendered multisampled texture is not expressible yet (b1-cs-msread-uninit is the program).

    # ---- B2. vertex texture3d sample with an explicit level (the per-lane form is vtxlod-vs-3d-lod) ----
    t3 = {'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'mips': True, 'levels': LVCOL, 'type': 7, 'depth3d': 16}
    tc = {'fmt': 70, 'w': 16, 'h': 16, 'usage': 1, 'mips': True, 'levels': LVCOL, 'type': 5}	# filllevels fills face 0 (+X) only
    VB2 = {	# expected point colours (LVCOL): vid: L0..L3 / L2 x 4 / L2 x 4 / cube: L0..L3
        '3d-lodvid': ('texture3d<float>', 't.sample(s, float3(v[vid].xy * 0.5 + 0.5, 0.5), level(float(vid)))', t3, None),
        '3d-lodconst': ('texture3d<float>', 't.sample(s, float3(v[vid].xy * 0.5 + 0.5, 0.5), level(2.0))', t3, None),
        '3d-lodunif': ('texture3d<float>', 't.sample(s, float3(v[vid].xy * 0.5 + 0.5, 0.5), level(lv))', t3, f4(2.0)),
        'cube-lodvid': ('texturecube<float>', 't.sample(s, float3(1.0, v[vid].xy), level(float(vid)))', tc, None),
    }
    for n, (tt, expr, tx, lv) in VB2.items():
        src = VHEAD + ('vertex VL vs_k(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]], %s%s t [[texture(0)]], sampler s [[sampler(0)]]) {\n'
                       '    VL o; o.pos = float4(v[vid].xy, 0, 1); o.ps = 8.0; o.col = %s; return o; }\n'
                       % ('constant float &lv [[buffer(2)]], ' if lv else '', tt, expr))
        d = gdraw('vs_k', 'fs_vl', VPTS, 4, prim=0, vtextures=[tx], vsampler={'mip': 1})
        if lv:
            d['vconst'] = [{'idx': 2, 'data': lv}]
        G('b2-vs-' + n, fcase(src, [d]))

    # ---- B3. fragment texture3d / texturecube sample with level(), bias(), gradient3d() / gradientcube() ----
    # 16^3 / 16^2 textures with one colour per level, a 16x16 target over them (base lod 0), nearest mip:
    # level(2) -> L2, bias(1) -> L1, gradient 0.25 (x 16 texels = 4) -> L2
    B3 = {
        '3d-level': ('texture3d<float>', 't.sample(s, float3(in.uv, 0.5), level(2.0))', t3),
        '3d-bias': ('texture3d<float>', 't.sample(s, float3(in.uv, 0.5), bias(1.0))', t3),
        '3d-grad': ('texture3d<float>', 't.sample(s, float3(in.uv, 0.5), gradient3d(float3(0.25, 0, 0), float3(0, 0.25, 0)))', t3),
        '3d-level-pix': ('texture3d<float>', 't.sample(s, float3(in.uv, 0.5), level(float(uint(in.pos.x) & 3u)))', t3),
        'cube-level': ('texturecube<float>', 't.sample(s, float3(1.0, in.uv * 2.0 - 1.0), level(2.0))', tc),
        'cube-bias': ('texturecube<float>', 't.sample(s, float3(1.0, in.uv * 2.0 - 1.0), bias(1.0))', tc),
        'cube-grad': ('texturecube<float>', 't.sample(s, float3(1.0, in.uv * 2.0 - 1.0), gradientcube(float3(0, 0.5, 0), float3(0, 0, 0.5)))', tc),
    }
    for n, (tt, expr, tx) in B3.items():
        src = QH30 + 'fragment float4 fs_x(QV in [[stage_in]], %s t [[texture(0)]], sampler s [[sampler(0)]]) { return %s; }\n' % (tt, expr)
        G('b3-fs-' + n, fcase(src, [gdraw('vs_qq', 'fs_x', QUAD, 6, textures=[dict(tx, idx=0)], sampler={'mip': 1})]))

    # ---- B6. a 4x surface stored (store / storeAndMultisampleResolve), then read per sample (B1 with values) ----
    # gpusession.js honours colors[j]['store'] on a 4x attachment (1 = store, 3 = storeAndMultisampleResolve) and names
    # the 4x texture 'p<i>c<j>ms' so a later pass can bind it ({'from': 'p0c0ms'}). Getting at the samples needs a shader
    # (getBytes / blits cannot read a multisampled texture), so pass 1 reads samples 0..3 into four rgba8 targets.
    # Pass 0: red triangle DIAG_A, green DIAG_B over a blue clear; p0c0 is the resolve (store 3) / unused (store 1).
    # 119x131 runs last (after B7): on 2026-11-30 the 4x store at 119x131 hung iOS's GPU (backboardd watchdog, reboot)
    def b6(w, h):
        for sn, st in (('store', 1), ('storeresolve', 3)):
            p0 = gpass([gcol('rgba8', (0, 0, 1, 1), store=st)], draws=[gdraw(verts=DIAG_A, col=(1, 0, 0, 1)), gdraw(verts=DIAG_B, col=(0, 1, 0, 1))])
            p0['samples'] = 4
            p1 = gpass(rgba4(), draws=[gdraw('vs_qq', 'fs_msr', QUAD, 6, textures=[{'from': 'p0c0ms', 'idx': 0}])])
            G('b6-ms4-%s-%dx%d' % (sn, w, h), gspec([p0, p1], w, h, src=GSRC + QH30 + MSR, readback='full'))
    b6(64, 64)

    # ---- B7. per-sample shading at 4x: [[sample_id]], [[sample_mask]] in / out, sample / centroid interpolation ----
    # interpolate_at_offset / interpolate_at_sample (interpolant<T, P>) are MSL 2.3 (iOS 14): not in iOS 12's Metal,
    # skipped. The closest iOS 12 forms are the [[sample_perspective]] / [[centroid_perspective]] qualifiers (GLES
    # 'sample in' / 'centroid in'), captured instead. Two triangles sharing a diagonal over a 16x16 4x target, resolved.
    QS = ('struct QV { float4 pos [[position]]; float2 uv; };\n'
          'vertex QV vs_qq(uint vid [[vertex_id]], constant float4 *v [[buffer(0)]]) { QV o; o.pos = v[vid]; o.uv = v[vid].xy * 0.5 + 0.5; return o; }\n')
    B7 = {
        'sampleid': 'fragment float4 fs_x(QV in [[stage_in]], uint sid [[sample_id]]) { return float4(sid == 0u, sid == 1u, sid == 2u, sid == 3u ? 1.0 : 0.5); }',
        'sampleid-pos': 'fragment float4 fs_x(QV in [[stage_in]], uint sid [[sample_id]]) { return float4(fract(in.pos.xy), float(sid) / 4.0, 1.0); }',
        'maskout-const': 'struct FM { float4 c [[color(0)]]; uint m [[sample_mask]]; };\nfragment FM fs_x(QV in [[stage_in]]) { FM f; f.c = float4(1, 0, 0, 1); f.m = 0x5u; return f; }',
        'maskout-pix': 'struct FM { float4 c [[color(0)]]; uint m [[sample_mask]]; };\nfragment FM fs_x(QV in [[stage_in]]) { FM f; f.c = float4(0, 1, 0, 1); f.m = uint(in.pos.x) & 15u; return f; }',
        'maskin': 'fragment float4 fs_x(QV in [[stage_in]], uint m [[sample_mask]]) { return float4(float(popcount(m)) / 4.0, float(m & 1u), float((m >> 3) & 1u), 1.0); }',
        'interp-sample': 'struct QI { float4 pos [[position]]; float2 uv [[sample_perspective]]; };\nfragment float4 fs_x(QI in [[stage_in]]) { return float4(in.uv, 0, 1); }',
        'interp-centroid': 'struct QI { float4 pos [[position]]; float2 uv [[centroid_perspective]]; };\nfragment float4 fs_x(QI in [[stage_in]]) { return float4(in.uv, 0, 1); }',
    }
    for n, fs in B7.items():
        G('b7-ms4-' + n, fcase(QS + fs + '\n', [gdraw('vs_qq', 'fs_x', DIAG_A), gdraw('vs_qq', 'fs_x', DIAG_B)], samples=4))
    b6(119, 131)
    return out

def cap1218_cases():
    """(name, 'gfx' | 'compute', spec) for gpugfx.py --set cap1218 (re/IOS-CAPTURE-NEXT.md, session 2026-12-18).
    The cases CTS is blocked on after c31; phase B snapshots the compute cases too (their CDM blocks), A3 first."""
    out = []
    G = lambda n, s: out.append(('d18-' + n, 'gfx', s))
    C = lambda n, s: out.append(('d18-' + n, 'compute', s))
    # ---- A3. threadgroup barrier past one SIMD group: Apple's per-dispatch CDM blocks (KERNEL0 / KERNEL8, the PDS
    # data) for groups of 32..256, 1 and 4 groups. The 11-30 session has these programs (user space) but no CDM
    # stream; ours (G4P_TGBARRIER, the same program words) hangs. Control: the same size with no barrier.
    bar = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]],\n'
           '              uint g [[threadgroup_position_in_grid]], uint n [[threads_per_threadgroup]]) {\n'
           '    t[l] = l * 5u + 1u + g; threadgroup_barrier(mem_flags::mem_threadgroup); o[g * n + l] = t[(l + n / 2u + 3u) % n]; }')
    nobar = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]],\n'
             '              uint g [[threadgroup_position_in_grid]], uint n [[threads_per_threadgroup]]) {\n'
             '    t[l] = l * 5u + 1u + g; o[g * n + l] = t[l]; }')
    for n, groups in ((128, 1), (64, 1), (256, 1), (128, 4), (32, 1)):
        C('a3-bar-%d-x%d' % (n, groups), ccase(bar, [{'len': 4 * n * groups}], n, (groups, 1, 1), tgmem=[{'idx': 0, 'len': 4 * n}]))
    C('a3-nobar-128-x1', ccase(nobar, [{'len': 4 * 128}], 128, tgmem=[{'idx': 0, 'len': 4 * 128}]))
    # the 2-barrier loop (GLES shared_var work_group_size has one barrier; this checks repeated use)
    red = ('kernel void k(device uint *o [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], uint l [[thread_index_in_threadgroup]],\n'
           '              uint n [[threads_per_threadgroup]]) {\n'
           '    t[l] = l + 1u; threadgroup_barrier(mem_flags::mem_threadgroup);\n'
           '    for (uint s = n >> 1; s > 0u; s >>= 1) { if (l < s) t[l] += t[l + s]; threadgroup_barrier(mem_flags::mem_threadgroup); }\n'
           '    o[l] = t[l]; }')
    C('a3-reduce-128', ccase(red, [{'len': 4 * 128}], 128, tgmem=[{'idx': 0, 'len': 4 * 128}]))
    # a device-memory barrier only (GLES memoryBarrierShared vs memoryBarrierBuffer + barrier())
    devbar = ('kernel void k(device uint *o [[buffer(0)]], uint l [[thread_index_in_threadgroup]], uint n [[threads_per_threadgroup]]) {\n'
              '    o[l] = l * 3u + 7u; threadgroup_barrier(mem_flags::mem_device); o[n + l] = o[(l + n / 2u) % n]; }')
    C('a3-devbar-128', ccase(devbar, [{'len': 8 * 128}], 128))

    # ---- A8. depth compare on cube and 2D, fixed: every earlier compare case aborted inside Metal. Now private
    # depth textures (iOS: no shared depth) and a constexpr compare sampler (a compare function in a sampler
    # descriptor needs iOS GPU family 3). Values are undefined (never written): the program and state words matter.
    QHX = QH30
    dcube = {'fmt': 252, 'w': 16, 'h': 16, 'usage': 5, 'type': 5, 'storage': 2, 'idx': 0}
    d2 = {'fmt': 252, 'w': 16, 'h': 16, 'usage': 5, 'storage': 2, 'idx': 0}
    CS = 'constexpr sampler cs(compare_func::less, filter::linear);\n'
    CMP = {
        'cube': ('depthcube<float>', 't.sample_compare(cs, float3(1.0, in.uv * 2.0 - 1.0), 0.5)', dcube),
        'cube-lod0': ('depthcube<float>', 't.sample_compare(cs, float3(1.0, in.uv * 2.0 - 1.0), 0.5, level(0))', dcube),
        'cube-dref': ('depthcube<float>', 't.sample_compare(cs, float3(in.uv.x * 2.0 - 1.0, 1.0, in.uv.y), in.uv.x)', dcube),
        'cube-nocmp': ('depthcube<float>', 't.sample(cs2, float3(1.0, in.uv * 2.0 - 1.0))', dcube),
        '2d': ('depth2d<float>', 't.sample_compare(cs, in.uv, 0.5)', d2),
        '2d-lod0': ('depth2d<float>', 't.sample_compare(cs, in.uv, 0.5, level(0))', d2),
    }
    for n, (tt, expr, tx) in CMP.items():
        src = QHX + CS + 'constexpr sampler cs2(filter::linear);\n' + \
            'fragment float4 fs_x(QV in [[stage_in]], %s t [[texture(0)]]) { return float4(%s); }\n' % (tt, expr)
        G('a8-cmp-' + n, fcase(src, [gdraw('vs_qq', 'fs_x', QUAD, 6, textures=[tx])]))

    # ---- multi-target end of tile with 16-bit integer and 5551 targets (GLES3 fragment_out.random /
    # draw_buffers_indexed.random): RG16Uint 63, R16Uint 23, RGBA16Uint 113, BGR5A1Unorm 43, A1BGR5Unorm 41,
    # B5G6R5 40, RGBA8 70. Each target's value is a function of the pixel, read back whole.
    def col(fmt, bpp):
        return {'fmt': fmt, 'bpp': bpp, 'clear': [0, 0, 0, 0]}
    T = {	# MTL format: (bpp, MSL type, expression)
        70: (4, 'float4', 'float4(in.uv, 0.25, 1.0)'),
        63: (4, 'uint2', 'uint2(p.x * 1000u + 7u, p.y * 3000u + 0x8000u)'),
        23: (2, 'uint', 'p.x * 4000u + p.y + 3u'),
        113: (8, 'uint4', 'uint4(p.x * 999u, p.y * 777u + 1u, 0xfedcu, p.x ^ p.y)'),
        43: (2, 'float4', 'float4(in.uv.x, 0.5, in.uv.y, (p.x & 1u) ? 1.0 : 0.0)'),
        41: (2, 'float4', 'float4(in.uv.y, in.uv.x, 0.25, (p.y & 1u) ? 1.0 : 0.0)'),
        40: (2, 'float4', 'float4(in.uv, 0.75, 1.0)'),
        53: (4, 'uint', 'p.x * 65536u + p.y'),
    }
    MRT = {
        'rg16u': [70, 63],
        'rgb5a1': [70, 43],
        'a1bgr5': [70, 41],
        'r16u-rgb5a1': [63, 23, 43],
        'mix4-112': [70, 63, 43, 53],	# 32 + 32 + 16 + 32 bits
        'mix4-144': [70, 63, 43, 113],	# past 128 bits (fragment_out.random.33-like)
        'mix4-16': [23, 43, 40, 41],	# four 16-bit targets
    }
    for n, fmts in MRT.items():
        mem = ' '.join('%s c%d [[color(%d)]];' % (T[f][1], i, i) for i, f in enumerate(fmts))
        body = ' '.join('m.c%d = %s;' % (i, T[f][2]) for i, f in enumerate(fmts))
        src = QH30 + 'struct MO { %s };\nfragment MO fs_m(QV in [[stage_in]]) { uint2 p = uint2(in.pos.xy); MO m; %s return m; }\n' % (mem, body)
        G('mrt-' + n, fcase(src, [gdraw('vs_qq', 'fs_m', QUAD, 6)], colors=[col(f, T[f][0]) for f in fmts]))
    # 4 targets at 4x with a triangle edge (partial coverage): Apple's end of tile for 4 targets x 4 samples
    src = QH30 + ('struct M4 { float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]]; float4 d [[color(3)]]; };\n'
                  'fragment M4 fs_m4(QV in [[stage_in]]) { M4 m; m.a = float4(1, 0, 0, 1); m.b = float4(0, 1, 0, 1); m.c = float4(0, 0, 1, 1); m.d = float4(1, 1, 0, 1); return m; }\n')
    G('mrt4-ms4-edge', fcase(src, [gdraw('vs_qq', 'fs_m4', DIAG_A, 3)], colors=[col(70, 4) for _ in range(4)], samples=4))
    return out


def cap1223_cases():
    """(name, 'gfx' | 'compute', spec) for gpugfx.py --set cap1223 (re/IOS-CAPTURE-NEXT.md "Session compute 2"): the
    encoder refusals of the 2026-12-21 Vulkan 1/20 census (var/census-vk-f20-1221) that no capture has an Apple form
    for. Our encoder refuses each; Apple's program (and readback) is the reference."""
    out = []
    G = lambda n, s: out.append(('d23-' + n, 'gfx', s))
    C = lambda n, s: out.append(('d23-' + n, 'compute', s))
    # ---- depthf (44), 36 cases: pipeline.*.multisample.misc.multi_renderpass.r8g8b8a8_unorm_r16g16b16a16_sfloat_
    # r16g16b16a16_sint_d32_sfloat_s8_uint.random_*: a fragment writing depth next to three targets (one integer),
    # at 4 samples and at 1, depth Depth32Float_Stencil8 (260)
    src = QH30 + ('struct FO { float4 a [[color(0)]]; half4 b [[color(1)]]; int4 c [[color(2)]]; float d [[depth(any)]]; };\n'
                  'fragment FO fs_d(QV in [[stage_in]]) { int2 p = int2(in.pos.xy); FO o; o.a = float4(in.uv, 0.25, 1.0);\n'
                  '    o.b = half4(half(in.uv.y), 0.5h, half(in.uv.x), 1.0h); o.c = int4(p.x - 8, p.y * 300, -7, p.x ^ p.y);\n'
                  '    o.d = in.uv.x * 0.5 + 0.25; return o; }\n')
    cols = [{'fmt': 70, 'bpp': 4, 'clear': [0, 0, 0, 0]}, {'fmt': 115, 'bpp': 8, 'clear': [0, 0, 0, 0]},
            {'fmt': 114, 'bpp': 8, 'clear': [0, 0, 0, 0]}]
    # 4 samples: left out, it took iOS 12.5.8 down (SpringBoard / frida gone, an unjailbroken reboot; 12-21)
    for s in (1,):
        p = gpass(cols, draws=[gdraw('vs_qq', 'fs_d', QUAD, 6, depth={'func': 1, 'write': 1})],
                  depth={'fmt': 260, 'stencil': 0})
        if s > 1:
            p['samples'] = s
        G('depthf-mrt3-ms%d' % s, gspec([p], 16, 16, src=src, readback='full'))
    # depth only with one target and discard (HANDOFF-GPU: "depthf+discard (need iOS forms)")
    src = QH30 + ('struct FD { float4 a [[color(0)]]; float d [[depth(any)]]; };\n'
                  'fragment FD fs_dd(QV in [[stage_in]]) { if (((uint(in.pos.x) ^ uint(in.pos.y)) & 3u) == 0u) discard_fragment();\n'
                  '    FD o; o.a = float4(in.uv, 0.5, 1.0); o.d = in.uv.y; return o; }\n')
    G('depthf-discard', gspec([gpass([{'fmt': 70, 'bpp': 4, 'clear': [0, 0, 0, 0]}],
                                     draws=[gdraw('vs_qq', 'fs_dd', QUAD, 6, depth={'func': 1, 'write': 1})],
                                     depth={'fmt': 260, 'stencil': 0})], 16, 16, src=src, readback='full'))
    # ---- pck.prog (17), 12 cases: robustness2 storage_image.no_fmt_qual r32i / r32f stores (2d, cube) from compute
    for n, (tt, ty, fmt, val, typ) in {
            'r32i-2d': ('texture2d<int, access::write>', None, 54, 'int4(int(g.x) - 5, 0, 0, 0)', None),
            'r32f-2d': ('texture2d<float, access::write>', None, 55, 'float4(float(g.x) * 0.5 - 1.0, 0, 0, 0)', None),
            'r32i-cube': ('texturecube<int, access::write>', 5, 54, 'int4(int(g.x * 3u + g.y) - 9, 0, 0, 0)', 'cube'),
            'r32u-2d': ('texture2d<uint, access::write>', None, 53, 'uint4(g.x * 0x10001u + g.y, 0, 0, 0)', None)}.items():
        tex = {'idx': 0, 'fmt': fmt, 'w': 16, 'h': 16, 'usage': 2}
        if ty:
            tex['type'] = ty
        coord = 'g.xy, g.z % 6u' if typ == 'cube' else 'g.xy'
        src = 'kernel void k(%s t [[texture(0)]], uint3 g [[thread_position_in_grid]]) { t.write(%s, %s); }' % (tt, val, coord)
        C('store-' + n, ccase(src, [], (16, 16, 1), (1, 1, 6 if typ == 'cube' else 1), textures=[tex]))
    # ---- smp (40), 8 cases: image.load_store.without_any_format snorm reads (rgba8 / rgba16 snorm) in compute
    # rgba16snorm (112) left out: the load took iOS 12.5.8 down like the 4-sample case (12-21)
    for n, fmt in (('rgba8snorm', 72),):
        src = ('kernel void k(texture2d<float, access::read> t [[texture(0)]], device float4 *o [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {\n'
               '    o[g.y * 16u + g.x] = t.read(g); }')
        C('load-' + n, ccase(src, [{'len': 16 * 256}], (16, 16, 1),
                             textures=[{'idx': 0, 'fmt': fmt, 'w': 16, 'h': 16, 'usage': 1, 'init': pattern(16, 16, 4 if fmt == 72 else 8)}]))
    # ---- smp.wrt (41), 2 cases: image.mismatched_formats.image_write r8g8b8a8_uint data into rgb10a2ui
    src = 'kernel void k(texture2d<uint, access::write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) { t.write(uint4(g.x * 60u, g.y * 61u, 1000u - g.x, g.y & 3u), g); }'
    C('store-rgb10a2ui', ccase(src, [], (16, 16, 1), textures=[{'idx': 0, 'fmt': 91, 'w': 16, 'h': 16, 'usage': 2}]))
    return out
