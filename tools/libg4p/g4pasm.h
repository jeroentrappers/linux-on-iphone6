/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * g4pasm.h - A8 (G4P) USC encoder in C: a port of tools/g4pisa/g4pasm.py (re/GPU-BRINGUP.md 8.52-8.75).
 * Encodings only (observed on the hardware), no Apple code. A program is built into a struct g4p_prog.
 */
#ifndef G4PASM_H
#define G4PASM_H
#include <stddef.h>
#include <stdint.h>

#define G4P_PROG_MAX	1024	/* halfwords */

struct g4p_prog {
	uint16_t w[G4P_PROG_MAX];
	size_t n;
};

/* instruction emitters (append to p) */
void g4pasm_mov_imm(struct g4p_prog *p, unsigned rd, uint32_t imm);
void g4pasm_mov_uniform(struct g4p_prog *p, unsigned rd, unsigned half);
void g4pasm_alu2(struct g4p_prog *p, const char *op, unsigned rd, unsigned ra, unsigned rb, int last_a, int last_b);
void g4pasm_add_imm(struct g4p_prog *p, unsigned rd, unsigned rs, unsigned imm);
void g4pasm_load_u32(struct g4p_prog *p, unsigned rd);
void g4pasm_wait(struct g4p_prog *p);
void g4pasm_group_id_r2(struct g4p_prog *p);
void g4pasm_store_u32(struct g4p_prog *p);
/* r2 = (r2 + c) ^ d etc.: ops on r2 with r3 scratch */
void g4pasm_op_imm(struct g4p_prog *p, const char *op, uint32_t c);

/*
 * 9.12 graphics (8.99 / 9.08, tools/g4pisa/g4pasm.py): a vertex program writing the fetched float4 (r0..r3) to
 * outputs 0..3; a pixel program writing a constant colour as packed f16 pairs to the output registers; the
 * end-of-tile store (the emit alone)
 */
void g4pasm_vertex(struct g4p_prog *p);
/* 9.13: r0..r(n-1) to outputs 0..n-1 (n >= 4) */
void g4pasm_vertex_n(struct g4p_prog *p, unsigned n);
/* 9.13: pixel output = the interpolated four-component varying */
void g4pasm_pixel_varying4(struct g4p_prog *p);
void g4pasm_pixel_tex2d(struct g4p_prog *p);
void g4pasm_pixel_const(struct g4p_prog *p, const float rgba[4]);
void g4pasm_eot_store(struct g4p_prog *p);

/* whole programs: out = bytes (padded, with the end word); returns the size or -1 */
int g4pasm_frame(const struct g4p_prog *body, const struct g4p_prog *stores, unsigned nregs, unsigned count_half,
		 int keep_r0, uint8_t *out, size_t cap);
/* o[gid] = f(a[gid]) (two buffers) or o[gid] = f(gid) (one buffer); ops = instructions on r2 */
int g4pasm_grid_map(unsigned n, const struct g4p_prog *ops, uint8_t *out, size_t cap);
int g4pasm_grid_1d(unsigned n, const struct g4p_prog *ops, uint8_t *out, size_t cap);
#endif
