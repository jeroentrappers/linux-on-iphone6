#include <stdlib.h>
// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* g4pasm.c - see g4pasm.h; mirrors tools/g4pisa/g4pasm.py function by function */
#include <string.h>
#include "g4pasm.h"

static void emit(struct g4p_prog *p, const uint16_t *w, size_t n)
{
	for (size_t i = 0; i < n && p->n < G4P_PROG_MAX; i++)
		p->w[p->n++] = w[i];
}
#define EMIT(p, ...) do { const uint16_t _w[] = { __VA_ARGS__ }; emit(p, _w, sizeof(_w) / 2); } while (0)

void g4pasm_mov_imm(struct g4p_prog *p, unsigned rd, uint32_t imm)
{
	uint16_t w0 = 0x0198 | ((imm >> 9) & 1) << 13, w1 = 0x0300 | 2 * rd;
	uint16_t w2 = 0x0101 | (imm & 0x3f) << 1;
	uint16_t w3 = 0x0120 | ((imm >> 6) & 7) << 1 | ((imm >> 10) & 1) << 4 | ((imm >> 14) & 3) << 6 |
		      ((imm >> 11) & 7) << 12;
	if (imm >= 0x10000) {
		w3 |= 1 | ((imm >> 24) & 1) << 15;
		EMIT(p, w0, w1, w2, w3, 0x0100 | ((imm >> 16) & 0xff) | ((imm >> 25) & 0x7f) << 9, 0x0154, 0x0038);
	} else {
		EMIT(p, w0, w1, w2, w3, 0x0154, 0x0038);
	}
}

void g4pasm_mov_uniform(struct g4p_prog *p, unsigned rd, unsigned half)
{
	EMIT(p, 0x0198, 0x0300 | 2 * rd, 0x0181 | (half / 2) << 2, 0x4100, 0x0154, 0x0038);
}

static uint16_t alu_op(const char *op)
{
	static const struct { const char *n; uint16_t w; } t[] = {
		{ "add", 0x00a1 }, { "sub", 0x00a9 }, { "and", 0x00c8 }, { "or", 0x00ce }, { "xor", 0x00c6 },
		{ "fadd", 0x0044 }, { "fsub", 0x4044 }, { "fmul", 0x0048 },
	};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (!strcmp(op, t[i].n))
			return t[i].w;
	return 0xffff;
}

void g4pasm_alu2(struct g4p_prog *p, const char *op, unsigned rd, unsigned ra, unsigned rb, int last_a, int last_b)
{
	uint16_t a = (last_a ? 0x80 : 0) | ra << 2, b = (last_b ? 0x81 : 0x01) | rb << 2;
	EMIT(p, 0x3199, 0x0300 | 2 * rd, a | b << 8, alu_op(op));
}

void g4pasm_add_imm(struct g4p_prog *p, unsigned rd, unsigned rs, unsigned imm)
{
	EMIT(p, 0x1199, 0x0300 | 2 * rd, (0x01 | (imm & 0x3f) << 1) | (0x81 | rs << 2) << 8, 0x0120, 0x01a1, 0x0070);
}

void g4pasm_load_u32(struct g4p_prog *p, unsigned rd) { EMIT(p, 0x2510, 0x0500 | 2 * rd, 0x0100, 0x0020); }
void g4pasm_wait(struct g4p_prog *p) { EMIT(p, 0x004d); }
void g4pasm_group_id_r2(struct g4p_prog *p) { EMIT(p, 0x1516, 0x0004, 0x004d); }
void g4pasm_store_u32(struct g4p_prog *p) { EMIT(p, 0x2510, 0x0504, 0x8100, 0x4020); }

void g4pasm_op_imm(struct g4p_prog *p, const char *op, uint32_t c)
{
	g4pasm_mov_imm(p, 3, c);
	if (!strcmp(op, "sub") || !strcmp(op, "fsub"))
		g4pasm_alu2(p, op, 2, 2, 3, 1, 1);
	else
		g4pasm_alu2(p, op, 2, 2, 3, 1, 1);
}

int g4pasm_frame(const struct g4p_prog *body, const struct g4p_prog *stores, unsigned nregs, unsigned count_half,
		 int keep_r0, uint8_t *out, size_t cap)
{
	struct g4p_prog w = { .n = 0 };
	unsigned rr = 2 * nregs;
	EMIT(&w, 0x1181, (keep_r0 ? 0x0181 : 0x8181) | 2 * count_half, 0x4100, 0xacb7, 0x01c8, 0x0300 | rr, 0x0101,
	     0x0120, 0x46d1);
	emit(&w, body->w, body->n);
	size_t skip = w.n;
	EMIT(&w, 0x0900, 0, 0x0000);
	emit(&w, stores->w, stores->n);
	size_t pop = w.n;
	w.w[skip + 1] = 0x0100 | (2 * (pop - skip));
	if (2 * (pop - skip) > 0xff) {
		/* too far for the skip's byte offset: drop the skip (optional, 9.30) */
		memmove(&w.w[skip], &w.w[skip + 3], 2 * (w.n - skip - 3));
		w.n -= 3;
		pop -= 3;
	}
	EMIT(&w, 0x21c8, 0x0300 | rr, 0x0180 | 2 * rr, 0x46d2);
	size_t jmp = w.n, end = ((2 * (jmp + 3) + 63) / 64) * 64;
	EMIT(&w, 0x0100, 0x0100 | (end - 2 * jmp), 0x0000);
	while (2 * w.n < end)
		EMIT(&w, 0xc000);
	EMIT(&w, 0x8000);
	if (2 * w.n > cap || w.n >= G4P_PROG_MAX)
		return -1;
	for (size_t i = 0; i < w.n; i++) {
		out[2 * i] = w.w[i] & 0xff;
		out[2 * i + 1] = w.w[i] >> 8;
	}
	return 2 * w.n;
}

static void gid_r2(struct g4p_prog *b, unsigned n)
{
	g4pasm_add_imm(b, 6, 0, 0);			/* r6 = local index */
	g4pasm_group_id_r2(b);				/* r2 = group ID (r3, r4 clobbered) */
	for (unsigned s = n; s > 1; s >>= 1)
		g4pasm_alu2(b, "add", 2, 2, 2, 1, 1);	/* r2 *= n */
	g4pasm_alu2(b, "add", 2, 2, 6, 1, 1);		/* r2 = global ID */
}

int g4pasm_grid_1d(unsigned n, const struct g4p_prog *ops, uint8_t *out, size_t cap)
{
	struct g4p_prog b = { .n = 0 }, e = { .n = 0 };
	if (n & (n - 1))
		return -1;
	gid_r2(&b, n);
	g4pasm_alu2(&b, "add", 5, 2, 2, 0, 0);
	g4pasm_alu2(&b, "add", 5, 5, 5, 1, 1);
	g4pasm_mov_uniform(&b, 0, 0);
	g4pasm_alu2(&b, "add", 0, 0, 5, 1, 1);
	g4pasm_mov_uniform(&b, 1, 2);
	emit(&b, ops->w, ops->n);
	g4pasm_store_u32(&b);
	return g4pasm_frame(&e, &b, 7, 4, 1, out, cap);
}

int g4pasm_grid_map(unsigned n, const struct g4p_prog *ops, uint8_t *out, size_t cap)
{
	struct g4p_prog b = { .n = 0 }, e = { .n = 0 };
	if (n & (n - 1))
		return -1;
	gid_r2(&b, n);
	g4pasm_alu2(&b, "add", 5, 2, 2, 1, 1);		/* r5 = 2 gid; r2 dead */
	g4pasm_alu2(&b, "add", 5, 5, 5, 1, 1);		/* r5 = 4 gid */
	g4pasm_mov_uniform(&b, 0, 0);
	g4pasm_alu2(&b, "add", 0, 0, 5, 1, 0);		/* r0 = a lo + 4 gid (r5 stays live) */
	g4pasm_mov_uniform(&b, 1, 2);
	g4pasm_load_u32(&b, 2);
	g4pasm_wait(&b);
	emit(&b, ops->w, ops->n);
	g4pasm_mov_uniform(&b, 0, 4);
	g4pasm_alu2(&b, "add", 0, 0, 5, 1, 1);
	g4pasm_mov_uniform(&b, 1, 6);
	g4pasm_store_u32(&b);
	/* G4P_NREGS: a bigger register window for probes past r6 (9.55) */
	const unsigned nr = getenv("G4P_NREGS") ? (unsigned)atoi(getenv("G4P_NREGS")) : 7;
	return g4pasm_frame(&e, &b, nr, 8, 1, out, cap);
}

/* IEEE half from float (round to nearest even), for the f16 pixel outputs */
static uint16_t f16(float x)
{
	uint32_t u, sign, e, m;

	memcpy(&u, &x, 4);
	sign = (u >> 16) & 0x8000;
	e = (u >> 23) & 0xff;
	m = u & 0x7fffff;
	if (e == 0xff)
		return sign | 0x7c00 | (m ? 0x200 : 0);
	if (e < 113) {	/* subnormal or zero */
		if (e < 102)
			return sign;
		m |= 0x800000;
		uint32_t sh = 126 - e, r = m >> sh, rem = m & ((1u << sh) - 1), half = 1u << (sh - 1);
		r += rem > half || (rem == half && (r & 1));
		return sign | r;
	}
	if (e > 142)
		return sign | 0x7c00;
	uint32_t h = (e - 112) << 10 | m >> 13, rem = m & 0x1fff;
	h += rem > 0x1000 || (rem == 0x1000 && (h & 1));
	return sign | h;
}

void g4pasm_vertex(struct g4p_prog *p)
{
	EMIT(p, 0x141e, 0x151e, 0x0102, 0x0001, 0x151e, 0x0104, 0x0002);
	EMIT(p, 0x0100, 0x0100 | (0x40 - 2 * (unsigned)p->n), 0x0000);	/* jump to the final write at +0x40 */
	while (2 * p->n < 0x40)
		EMIT(p, 0xc000);
	EMIT(p, 0x155e, 0xc106, 0x0003, 0x0000);
}

void g4pasm_vertex_n(struct g4p_prog *p, unsigned n)
{
	EMIT(p, 0x141e);
	for (unsigned r = 1; r + 1 < n; r++)
		EMIT(p, 0x151e, 0x0100 | 2 * r, r);
	EMIT(p, 0x0100, 0x0100 | (0x40 - 2 * (unsigned)p->n), 0x0000);
	while (2 * p->n < 0x40)
		EMIT(p, 0xc000);
	EMIT(p, 0x155e, 0xc100 | 2 * (n - 1), n - 1, 0x0000);
}

void g4pasm_pixel_varying4(struct g4p_prog *p)
{
	EMIT(p, 0x0118, 0xa100, 0x0104, 0x0004, 0x004d, 0x211c, 0x0900, 0x8200, 0x8000);
}

void g4pasm_pixel_const(struct g4p_prog *p, const float rgba[4])
{
	for (unsigned k = 0; k < 2; k++) {
		size_t at = p->n;
		g4pasm_mov_imm(p, 2 * k, f16(rgba[2 * k]) | (uint32_t)f16(rgba[2 * k + 1]) << 16);
		p->w[at + 1] = 0x0100 | 2 * k;	/* bank 1: output registers, 16-bit index */
	}
	EMIT(p, 0x211c, 0x0900, 0x8200, 0x8000);
}

void g4pasm_eot_store(struct g4p_prog *p)
{
	EMIT(p, 0x211c, 0x0900, 0x8200, 0x8000);
}

/* 9.14: iterate (u, v), sample the texture of shared registers 0..7 into the output registers, emit */
void g4pasm_pixel_tex2d(struct g4p_prog *p)
{
	EMIT(p, 0x1118, 0x8100, 0x0004, 0x004d, 0x591a, 0x4100, 0x0100, 0x0188, 0x0100, 0x8000, 0x004d,
	     0x211c, 0x0900, 0x8200, 0x8000);
}
