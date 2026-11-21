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
