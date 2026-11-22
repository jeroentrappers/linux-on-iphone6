// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* g4prender.c - see g4prender.h. Layout and words: re/GPU-BRINGUP.md 9.03..9.11 (tools/gpuios/g4ppass.py). */
#include <errno.h>
#include <string.h>
#include <sys/ioctl.h>
#include "apple_g4p_drm.h"
#include "g4prender.h"

#define CODE_BASE	0x300000000ULL	/* PDS / USC offsets are relative to the code heap (the DRM pool) */

/* code BO layout (offsets in the BO) */
enum {
	C_VS = 0x000, C_FS = 0x100, C_BG = 0x200, C_EOT = 0x300, C_TAU = 0x380, C_VSC = 0x400, C_VSD = 0x480,
	C_FSD = 0x500, C_FSC = 0x580, C_VRC = 0x600, C_BGD = 0x680, C_BGC = 0x700, C_EOD = 0x780, C_EOC = 0x800,
	C_T0 = 0x880, C_T30 = 0x900, C_T40 = 0x980, C_T60 = 0xa00, C_SOD = 0xa80, C_TAC = 0xb00, C_TAD = 0xb80,
	C_TAT = 0xc00, C_TAE = 0xc80, C_PBK = 0xd00, C_HLT = 0xd80, C_VSD2 = 0xe00, C_SIZE = 0x1000,
};
/* data BO: vertices, cover vertices, stream, PPP chunks, PBE page */
enum { D_VB2 = 0x0100, D_VDM = 0x1000, D_PPP = 0x1400, D_PBE = 0x2000, D_TEXST = 0x2800, D_VB = 0x3000,
       D_SIZE = 0x8000 };
/* scratch BO (9.00: zero buffers): tile/region buffer, TA +0x038, +0x050.., 3D +0x068, +0x070, stream-out */
enum { S_TB = 0x000000, S_38 = 0x200000, S_50 = 0x208000, S_68 = 0x210000, S_70 = 0x220000, S_SO = 0x230000,
       S_SIZE = 0x231000 };

static void w32(void *p, unsigned off, uint32_t v) { memcpy((uint8_t *)p + off, &v, 4); }
static void w64(void *p, unsigned off, uint64_t v) { memcpy((uint8_t *)p + off, &v, 8); }
static void words(void *p, unsigned off, const uint32_t *w, unsigned n) { memcpy((uint8_t *)p + off, w, 4 * n); }
static void hws(void *p, unsigned off, const struct g4p_prog *g) { memcpy((uint8_t *)p + off, g->w, 2 * g->n); }
static uint32_t f32(float x) { uint32_t u; memcpy(&u, &x, 4); return u; }
static unsigned clog2(unsigned n) { unsigned r = 0; while ((1u << r) < n) r++; return r; }

/* a USC task block (9.10): {USC offset, 0x10}, its PDS code f4000002 at +0x20, 0xc0 (or 0x1c0) at +0x40 */
static void task(void *code, unsigned at, uint32_t usc, uint32_t w40)
{
	uint32_t t[17] = { usc, 0x10, 0, 0, 0, 0, 0, 0, 0xf4000002, 0, 0, 0, 0, 0, 0, 0, w40 };
	words(code, at, t, 17);
}

int g4pr_build(struct g4p_dev *d, struct g4pr_pass *p)
{
	struct g4p_prog g;
	uint8_t *c, *dt;
	uint64_t cva, dva, sva, rva;
	unsigned w = p->w, h = p->h, tx = (w + 31) / 32, ty = (h + 31) / 32;
	unsigned mx = tx > 16 ? (tx + 15) & ~15u : 16, my = ty > 16 ? (ty + 15) & ~15u : 16;
	unsigned nchunk = 0;
	uint32_t s[96];
	unsigned n = 0;
	int r;

	int var = p->vcol != NULL;
	int tex = p->tex != NULL;
	unsigned side = 1;

	if (p->nverts > G4PR_MAX_VERTS || (tex && (var || !p->uvs)))
		return -EINVAL;
	while (tex && (side < p->tex_w || side < p->tex_h))
		side <<= 1;
	if (tex && (r = g4p_buf_new(d, 2 * side * side * 4 > 4096 ? 2 * side * side * 4 : 4096, &p->texbuf)))
		return r;
	memset(&p->code, 0, sizeof(p->code) * 5);
	if (p->depth && (r = g4p_buf_new(d, (w * h * 4 + 4095) & ~4095u, &p->zbuf)))
		return r;
	if ((r = g4p_code_new(d, C_SIZE, &p->code)) || (r = g4p_buf_new(d, D_SIZE, &p->data)) ||
	    (r = g4p_buf_new(d, S_SIZE, &p->scratch)) ||
	    (!p->ext_va && (r = g4p_buf_new(d, w * h * 4 > 4096 ? w * h * 4 : 4096, &p->rt))))
		return r;
	if (p->ext_va) {
		p->rt.va = p->ext_va;
		p->rt.cpu = NULL;
	}
	c = p->code.cpu; dt = p->data.cpu;
	cva = p->code.va; dva = p->data.va; sva = p->scratch.va; rva = p->rt.va;
	memset(c, 0, C_SIZE); memset(dt, 0, D_SIZE); memset(p->scratch.cpu, 0, S_SIZE);
	if (p->rt.cpu)
		memset(p->rt.cpu, 0x5a, p->rt.size);
#define OFF(x) ((uint32_t)(cva + (x) - CODE_BASE))
	/* USC programs (8.99, 9.08) */
	g.n = 0; if (var) g4pasm_vertex_n(&g, 8); else if (tex) g4pasm_vertex_n(&g, 6); else g4pasm_vertex(&g);
	hws(c, C_VS, &g);
	g.n = 0;
	if (p->fs_prog)
		g = *p->fs_prog;
	else if (var)
		g4pasm_pixel_varying4(&g);
	else if (tex)
		g4pasm_pixel_tex2d(&g);
	else
		g4pasm_pixel_const(&g, p->colour);
	hws(c, C_FS, &g);
	g.n = 0; g4pasm_pixel_const(&g, p->clear); hws(c, C_BG, &g);
	g.n = 0; g4pasm_eot_store(&g); hws(c, C_EOT, &g);
	{	/* T40's one-instruction program, the TA's empty one: jump to the end at +0x40 */
		uint16_t a[33] = { 0x011e, 0x7000, 0x0100, 0x013c, 0x0000 }, b[34] = { 0x0100, 0x0140, 0x0000 };
		for (int i = 5; i < 32; i++) a[i] = 0xc000;
		a[32] = 0x8000;
		for (int i = 3; i < 32; i++) b[i] = 0xc000;
		b[32] = 0x015e; b[33] = 0xa000;
		memcpy(c + C_TAU, a, sizeof(a));
		memcpy(c + C_TAE, b, sizeof(b));
	}
	/* PDS programs and data (9.10) */
	{
		uint64_t vb = dva + D_VB, vb2 = dva + D_VB2, pbe = dva + D_PBE, so = sva + S_SO;
		uint32_t vsc[] = { 0xe0180002, 0xfc000102, 0xd3000000 };
		const int wide = var || tex;	/* 8 dwords per vertex, stride 32 */
		uint32_t vsd[] = { (uint32_t)vb, vb >> 32, OFF(C_VS), 0x10, wide ? 0x80000008 : 0x80000004, 0, wide ? 0x20 : 0x10, 0 };
		uint32_t vsd2[] = { (uint32_t)vb2, vb2 >> 32, OFF(C_VS), 0x10, 0x80000004, 0, 0x10, 0 };
		uint32_t dout1[] = { 0xf4020000, 0xd3000000 }, halt = 0xd3000000;
		uint32_t eoc[] = { 0xf0060000, 0xf0080100, 0xf40a0200, 0xd3000000 };
		uint32_t t0[] = { (uint32_t)pbe, pbe >> 32, (uint32_t)(pbe + 0x10), (pbe + 0x10) >> 32, (uint32_t)(pbe + 0x20),
				  (pbe + 0x20) >> 32, 0x10000004, 0, 0x10008004, 0, 0x90010006, 0 };
		uint32_t t30[] = { (uint32_t)(pbe + 0x38), (pbe + 0x38) >> 32, 0x90000004, 0 };
		uint32_t t40[] = { (uint32_t)(pbe + 0x48), (pbe + 0x48) >> 32, 0x90000004, 0, OFF(C_TAU), 0x10, 0, 0 };
		uint32_t t60[] = { (uint32_t)(pbe + 0x38), (pbe + 0x38) >> 32, 0x90004004, 0, 0x10000004, 0, 0x90008004, 0 };
		uint32_t sod[] = { (uint32_t)(so + 0x58), (so + 0x58) >> 32, (uint32_t)(so + 0x60), (so + 0x60) >> 32,
				   0xd3000000, 0, 0x90004001, 0 };
		uint32_t tac[] = { 0xf0040001, 0xf0050101, 0xf4000302, 0xd3000000, 0, 0, 0, 0, 0xd3000000 };
		uint32_t pbk[17] = { 0xf0020000, 0xf4000202, 0xd3000000 }, hlt[17] = { 0x80 };
		/* PBE image words (9.09): twiddled, or linear (9.15: layout nibble 4, pitch in pixels - 1, bit 60) */
		uint64_t addr = p->ext_va ? (rva >> 2) << 16 | (p->pitch / 4 - 1) | 1ULL << 60 : (rva >> 2) << 16 | 1;
		uint32_t pbew[22] = { p->ext_va ? 0x60008864 : 0x60008861, (h - 1) << 16 | (w - 1) * 4, (uint32_t)addr,
				      addr >> 32, 0xfff, 0x02022400,
				      0, 0, f32(1), 0, 0, f32(1), 0, 0, f32(p->clear[0]), f32(p->clear[1]), f32(p->clear[2]),
				      f32(p->clear[3]), (uint32_t)rva, rva >> 32, 2, 0 };
		const float cover[3][4] = { { -1, -1, 0, 1 }, { 3, -1, 0, 1 }, { -1, 3, 0, 1 } };

		words(c, C_VSC, vsc, 3); words(c, C_VSD, vsd, 8); words(c, C_VSD2, vsd2, 8);
		if (tex) {	/* 9.14: two-component iterator; texture / sampler state DMA (PDS pointer 3) */
			uint32_t vrc[] = { 3, 0, 0x03050202, 0x80400000, 0xf0000004, 0xf4000104 };
			uint32_t fsc[] = { 0xf0040000, 0xf4060100, 0xd3000000 };
			task(c, C_FSD, OFF(C_FS), 0x80); words(c, C_FSC, fsc, 3); words(c, C_VRC, vrc, 6);
		} else if (var) {	/* 9.13: varying PDS program, no texture code */
			uint32_t vrc[] = { 3, 0, 0x030d0202, 0x80400000, 0xf0000004, 0xf4000104 };
			task(c, C_FSD, OFF(C_FS), 0x100); words(c, C_FSC, &halt, 1); words(c, C_VRC, vrc, 6);
		} else {
			task(c, C_FSD, OFF(C_FS), 0xc0); words(c, C_FSC, dout1, 2); words(c, C_VRC, &halt, 1);
		}
		task(c, C_BGD, OFF(C_BG), 0xc0); words(c, C_BGC, dout1, 2);
		task(c, C_EOD, OFF(C_EOT), 0xc0); words(c, C_EOC, eoc, 4);
		words(c, C_T0, t0, 12); words(c, C_T30, t30, 4); words(c, C_T40, t40, 8); words(c, C_T60, t60, 8);
		words(c, C_SOD, sod, 8); words(c, C_TAC, tac, 9);
		task(c, C_TAT, OFF(C_TAE), 0x1c0); w32(c, C_TAT + 0x24, 0xd3000000);
		pbk[16] = 0xc0; words(c, C_PBK, pbk, 17);
		hlt[16] = 0xd3000000; words(c, C_HLT, hlt, 17);
		words(dt, D_PBE, pbew, 22);
		if (tex) {	/* texels twiddled (Morton, y in the low bit); image state = the PBE words (9.14) */
			uint64_t tva = p->texbuf.va, a64 = (tva >> 2) << 16 | 1, st = dva + D_TEXST;
			uint32_t *tx32 = p->texbuf.cpu;
			for (unsigned y = 0; y < p->tex_h; y++)
				for (unsigned x = 0; x < p->tex_w; x++) {
					unsigned i = 0;
					for (unsigned b = 0; (1u << b) < side; b++)
						i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
					if (p->tex_linear)
						i = y * p->tex_w + x;
					tx32[i] = p->tex[y * p->tex_w + x];
					if (p->tex2)
						tx32[side * side + i] = p->tex2[y * p->tex_w + x];
				}
			if (p->tex_linear)	/* as the linear PBE words (9.15): pitch in pixels - 1, bit 60 */
				a64 = (tva >> 2) << 16 | (p->tex_w - 1) | 1ULL << 60;
			uint32_t ts[8] = { p->tex_linear ? 0x60000a64 : 0x60000a61, (p->tex_h - 1) << 16 | (p->tex_w - 1) * 4,
					   (uint32_t)a64, a64 >> 32, 0xfff, p->tex_sampler ? p->tex_sampler : 0x02002400, 0, 0 };
			if (p->tex_state)
				memcpy(ts, p->tex_state, sizeof(ts));
			words(dt, D_TEXST, ts, 8);
			if (p->tex2) {	/* state block 2 at +0x20: the second texture */
				const uint64_t b64 = ((tva + 4ULL * side * side) >> 2) << 16 | 1;
				uint32_t t2[8];
				memcpy(t2, ts, sizeof(t2));
				t2[2] = (uint32_t)b64;
				t2[3] = b64 >> 32;
				words(dt, D_TEXST + 0x20, t2, 8);
				if (p->tex2_packed) {	/* block at +0x40: image A, image B, sampler */
					words(dt, D_TEXST + 0x40, ts, 4);
					words(dt, D_TEXST + 0x50, t2, 4);
					words(dt, D_TEXST + 0x60, ts + 4, 4);
				}
			}
			uint32_t t60x[] = { (uint32_t)st, st >> 32, (uint32_t)(st + 0x10), (st + 0x10) >> 32,
					    0x10000004 | p->tex_img_at << 13, 0,
					    0x90000004 | (p->tex_img_at || p->tex_smp_at ? p->tex_smp_at : 4) << 13, 0 };
			if (p->tex2) {	/* two DMAs of 8 words: block 1 -> shared 0..7, block 2 -> shared 8..15 */
				const uint32_t t2x[] = { (uint32_t)st, st >> 32, (uint32_t)(st + 0x20), (st + 0x20) >> 32,
							 0x10000008, 0, 0x90000008 | 8 << 13, 0 };
				memcpy(t60x, t2x, sizeof(t2x));
				if (p->tex2_packed) {	/* as iOS's tex-two: 8 words -> shared 0, 4 words -> shared 8 */
					const uint32_t t3x[] = { (uint32_t)(st + 0x40), (st + 0x40) >> 32, (uint32_t)(st + 0x60),
								 (st + 0x60) >> 32, 0x10000008, 0, 0x90000004 | 8 << 13, 0 };
					memcpy(t60x, t3x, sizeof(t3x));
				}
			}
			words(c, C_T60, t60x, 8);
		}
		g4pr_set_verts(p, p->verts, p->vcol, p->nverts);
		memcpy(dt + D_VB2, cover, sizeof(cover));
	}
	/* PPP state chunks and the VDM control stream (8.96 / 8.97, 9.10 / 9.11) */
	{
#define PPP(...) do { uint32_t _w[] = { __VA_ARGS__ }; unsigned _n = sizeof(_w) / 4; uint64_t _va = dva + D_PPP + 0x40 * nchunk++; \
		words(dt, D_PPP + 0x40 * (nchunk - 1), _w, _n); s[n++] = _n << 8 | (uint32_t)(_va >> 32); s[n++] = (uint32_t)_va; } while (0)
		s[n++] = 0x44002f80; s[n++] = OFF(C_VSC); s[n++] = var ? 8 : tex ? 6 : 4; s[n++] = 0x842;	/* VDM_STATE: VS */
		PPP(0x001c0000, var ? 4 : tex ? 2 : 0, 0, 0);				/* varyings (f32 components) */
		s[n++] = 0x48002f80; s[n++] = OFF(C_VSD);				/* VDM_STATE: vertex data */
		if (tex) {
			PPP(0x000000c0, OFF(C_FSD), OFF(C_FSC), 0x01000410, p->tex_sizeinfo2 ? p->tex_sizeinfo2 : 0x00800000,
			    OFF(C_VRC));
			PPP(0x00000200, OFF(C_T60));					/* PDS pointer 3: texture DMA */
			PPP(0x00020000, 0x06010000);
		} else if (var) {
			PPP(0x000000c0, OFF(C_FSD), OFF(C_FSC), 0x00800420, p->discard ? 0x4000 : 0, OFF(C_VRC));	/* fragment PDS */
			PPP(0x00020000, 0x08010000);					/* output selects */
		} else {
			PPP(0x000000c0, OFF(C_FSD), OFF(C_FSC), 0x00800000, 0x00800000, OFF(C_VRC));
			PPP(0x00000200, OFF(C_T60));					/* PDS pointer 3 */
			PPP(0x00020000, 0x04010000);
		}
		if (p->depth)	/* 9.17: depth LESS with writes (B-depth-less) */
			PPP(0x0000001f, 0x03c00000, 0x00120f00, 0x0e000000, 0x00120f00, 0x0e000000);
		else		/* ISP: always, no depth */
			PPP(0x0000001f, 0x03c40000, 0x003e0f00 | (p->discard ? 0x04000000 : 0), 0x0e000000,
			    0x00100f00 | (p->discard ? 0x04000000 : 0), 0);
		PPP(0x00000c00, 0x80000000 | (tx - 1), ty - 1,	/* region clip in tiles (ppp.xml REGION_CLIP0/1, 9.20) */
		    f32(w / 2.0f), f32(w / 2.0f), f32(h / 2.0f), f32(-(h / 2.0f)),
		    f32(0), f32(1));							/* region clip, viewport */
		PPP(0x00210000, 0x1e3ce508, 0x000006a0);				/* PPP control, W clamp */
		PPP(0x00000020, 0);							/* depth bias / scissor */
		PPP(0x00c00000, 1, 0x11, OFF(C_SOD));					/* stream out */
		s[n++] = 0x6e000600; s[n++] = p->nverts; s[n++] = 0; s[n++] = 0;	/* TRI_LIST */
		s[n++] = 0x48002f80; s[n++] = OFF(C_VSD2);				/* cover draw (9.11) */
		PPP(0x0000001f, 0x03c40000, 0x00100000, 0x0000ff00, 0x00100000, 0x0000ff00);
		s[n++] = 0x6e000600; s[n++] = 3; s[n++] = 0; s[n++] = 0;
		PPP(0x02000000, (tx - 1) << 18 | (ty - 1), 0);				/* PPP terminate */
		s[n++] = 0xc0000000;							/* STREAM_TERMINATE */
		words(dt, D_VDM, s, n);
#undef PPP
	}
	/* TA command body: the user words of g4prender.gen_ta (9.03, 9.10) */
	{
		uint32_t *t = p->ta;
		memset(t, 0, sizeof(p->ta));
		w32(t, 0x004, 2); w32(t, 0x028, 0x1e3ce508); w32(t, 0x02c, 0x1e3ce508);
		w64(t, 0x030, sva + S_TB); w64(t, 0x038, sva + S_38); w32(t, 0x048, 0x88);
		w64(t, 0x050, sva + S_50 + 0x3200); w64(t, 0x058, sva + S_50 + 0x3010);
		w32(t, 0x060, 0x22000802); w32(t, 0x064, 0x14005); w32(t, 0x068, OFF(C_TAC)); w32(t, 0x070, OFF(C_TAD));
		w32(t, 0x074, OFF(C_TAC) + 0x10); w32(t, 0x078, 0x20800802); w32(t, 0x07c, 0x14021); w32(t, 0x080, OFF(C_TAC));
		w32(t, 0x088, OFF(C_TAD)); w32(t, 0x08c, OFF(C_TAC) + 0x10); w32(t, 0x090, OFF(C_TAT));
		w64(t, 0x0a0, dva + D_VDM);
		w32(t, 0x3ac, 0x88); w32(t, 0x3b0, 2);
		w32(t, 0x3b4, (((w + 15) & ~15u) - 1) | (h - 1) << 16); w32(t, 0x3b8, (tx - 1) | (ty - 1) << 12);
		w32(t, 0x3bc, mx << 16 | mx << 8 | mx * 3 / 4); w32(t, 0x3c0, my << 16 | my << 8 | my * 3 / 4);
		w32(t, 0x3c4, mx * my / 16); w32(t, 0x3c8, 0x22000);
		w64(t, 0x44c, sva + S_38); w32(t, 0x454, 0x8000); w32(t, 0x460, 0xc0);
		w64(t, 0x470, sva + S_50); w64(t, 0x490, sva + S_50 + 0x3200);
		w32(t, 0x540, 0xf); w32(t, 0x558, 0x290);
	}
	/* 3D command body (g4prender.gen_3d, 9.03 .. 9.10) */
	{
		uint32_t *t = p->td, sz0 = clog2(h) << 28 | (h - 1), sz1 = clog2(w) << 28 | (w - 1);
		uint32_t pbe1 = 0x2000001;
		if (p->ext_va) {	/* linear (9.05): pitch / 2 - 4, sizes without the log2 nibble */
			pbe1 = 0x2000000 | (p->pitch / 2 - 4);
			sz0 = h - 1;
			sz1 = w - 1;
		}
		static const unsigned slots[] = { 0x118, 0x4c0, 0x540 };
		memset(t, 0, sizeof(p->td));
		w32(t, 0x000, 1); w32(t, 0x004, 2); w32(t, 0x010, 0x140); w64(t, 0x020, sva + S_TB); w32(t, 0x028, 0x88);
		w32(t, 0x034, (mx / 4) << 16 | my / 4); w32(t, 0x038, 5 * mx * my / 16); w32(t, 0x060, 0x88);
		w64(t, 0x068, sva + S_68); w64(t, 0x070, sva + S_70); w32(t, 0x0a8, 5 * mx * my / 64);
		w32(t, 0x0b0, OFF(C_BGD)); w32(t, 0x0b4, OFF(C_BGC)); w32(t, 0x0c0, OFF(C_T30));
		w32(t, 0x0c8, 0x800000); w32(t, 0x0cc, 0x800000);
		for (unsigned i = 0; i < 3; i++) {
			w32(t, slots[i], 0x60a00000); w32(t, slots[i] + 4, pbe1);
			w32(t, slots[i] + 8, sz0); w32(t, slots[i] + 12, sz1);
			for (unsigned k = 1; k < 8; k++) {
				w32(t, slots[i] + 0x10 * k, 0x40);
				w32(t, slots[i] + 0x10 * k + 12, 0x4000);
			}
		}
		w32(t, 0x3a8, (mx / 4) << 16 | my / 4); w32(t, 0x3ac, f32(1)); w32(t, 0x3b0, 0x300); w32(t, 0x3b8, 0x1f);
		w32(t, 0x3bc, OFF(C_PBK)); w32(t, 0x3c0, OFF(C_T40)); w32(t, 0x3c4, 0x202); w32(t, 0x3c8, 0x1700f);
		w32(t, 0x3cc, 0x1fc); w32(t, 0x3d4, OFF(C_HLT));
		w64(t, 0x498, sva + S_70); w64(t, 0x4a8, sva + S_68);
		w32(t, 0x5c0, OFF(C_BGD)); w32(t, 0x5c4, OFF(C_BGC)); w32(t, 0x5d0, OFF(C_T30));
		w32(t, 0x5d8, 0x800000); w32(t, 0x5dc, 0x800000);
		w32(t, 0x5f0, OFF(C_EOD)); w32(t, 0x5f4, OFF(C_EOC)); w32(t, 0x600, OFF(C_T0));
		w32(t, 0x608, 0x1800000); w32(t, 0x60c, 0x800000);
		w32(t, 0x670, OFF(C_T40)); w32(t, 0x674, OFF(C_PBK)); w32(t, 0x678, 0x202);
		w32(t, 0x684, OFF(C_T40)); w32(t, 0x688, OFF(C_PBK)); w32(t, 0x68c, 0x202);
		w32(t, 0x698, f32(1)); w32(t, 0x69c, 0x300); w32(t, 0x6a0, 2);
		w32(t, 0x858, 1); w32(t, 0x87c, 0x10); w32(t, 0x8a0, 0x22b);
		if (p->depth) {	/* 9.04 ZLS: depth buffer, not stored, cleared to 1.0 */
			uint64_t zc = (uint64_t)((tx - 1) << 3) << 24 | 0x22000 | (tx - 1) << 3;
			static const unsigned zo[] = { 0x088, 0x090, 0x628, 0x630, 0x638 };
			w64(t, 0x080, zc); w64(t, 0x620, zc);
			for (unsigned i = 0; i < 5; i++)
				w64(t, zo[i], p->zbuf.va);
		}
	}
#undef OFF
	return 0;
}

void g4pr_set_verts(struct g4pr_pass *p, const float (*verts)[4], const float (*vcol)[4], unsigned n)
{
	float *v = (float *)((uint8_t *)p->data.cpu + D_VB);

	for (unsigned i = 0; i < n && i < G4PR_MAX_VERTS; i++) {
		memcpy(v, verts[i], 16);
		v += 4;
		if (vcol) {
			memcpy(v, vcol[i], 16);
			v += 4;
		} else if (p->tex) {
			v[0] = p->uvs[i][0];
			v[1] = p->uvs[i][1];
			v[2] = v[3] = 0;
			v += 4;
		}
	}
}

int g4pr_submit(struct g4p_dev *d, struct g4pr_pass *p, uint32_t *status, uint32_t *elapsed_us)
{
	struct drm_apple_g4p_submit_render a = { .ta_cmd = (uintptr_t)p->ta, .td_cmd = (uintptr_t)p->td };

	if (ioctl(d->fd, DRM_IOCTL_APPLE_G4P_SUBMIT_RENDER, &a))
		return -errno;
	*status = a.status;
	*elapsed_us = a.elapsed_us;
	return 0;
}

uint32_t g4pr_pixel(const struct g4pr_pass *p, unsigned x, unsigned y)
{
	unsigned i = 0;

	for (unsigned b = 0; (1u << b) < (p->w > p->h ? p->w : p->h); b++)
		i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
	return ((const uint32_t *)p->rt.cpu)[i];
}

void g4pr_free(struct g4p_dev *d, struct g4pr_pass *p)
{
	if (!p->ext_va)
		g4p_buf_free(d, &p->rt);
	if (p->depth)
		g4p_buf_free(d, &p->zbuf);
	if (p->tex)
		g4p_buf_free(d, &p->texbuf);
	g4p_buf_free(d, &p->scratch);
	g4p_buf_free(d, &p->data);
	g4p_buf_free(d, &p->code);
}
