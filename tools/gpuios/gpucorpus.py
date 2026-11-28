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
