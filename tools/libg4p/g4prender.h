/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * g4prender.h - render passes on the apple-g4p DRM node (re/GPU-BRINGUP.md 9.12): a port of
 * tools/gpuios/g4ppass.py (the user-side memory of a pass) and of the user words of g4prender.gen_ta / gen_3d
 * (the firmware TA / 3D command bodies; the kernel fills in the firmware words, SUBMIT_RENDER).
 * One BGRA8 twiddled colour target, no depth, one triangle list of float4 positions, a constant fragment colour.
 */
#ifndef G4PRENDER_H
#define G4PRENDER_H
#define G4PR_MAX_VERTS	128
#include <stdint.h>
#include "libg4p.h"

struct g4pr_pass {
	unsigned w, h;			/* target size (power-of-two tiles are not required) */
	const float (*verts)[4];	/* clip-space positions */
	unsigned nverts;
	float colour[4], clear[4];	/* RGBA, 0..1 */
	const float (*vcol)[4];		/* 9.13: per-vertex RGBA (interpolated) instead of colour; NULL = constant */
	int discard;			/* 9.48: the fragment program may discard (punch-through ISP pass, PDS flag) */
	int depth;			/* 9.17: a depth buffer (D32F, cleared to 1.0, LESS, not stored) */
	/* 9.15: render into an external linear buffer (a bound PRIME import: a scanout buffer) instead */
	uint64_t ext_va;
	uint32_t pitch;			/* bytes, multiple of 64 */
	/*
	 * 9.32: a texture sampled by the fragment program (instead of colour / vcol): tex_w x tex_h RGBA8 texels
	 * (row-major, R in the low byte), uploaded twiddled; uvs per vertex; tex_sampler: the sampler word
	 * (0 = nearest + clamp, 0x02002400). fs_prog / tex_state: experiment overrides (fragment program, the
	 * 8 state words DMA'd into the shared registers)
	 */
	const uint32_t *tex;
	unsigned tex_w, tex_h;
	const float (*uvs)[2];
	uint32_t tex_sampler;
	const struct g4p_prog *fs_prog;
	const uint32_t *tex_state;
	unsigned tex_img_at, tex_smp_at;	/* shared registers the image / sampler state are DMA'd to (0, 4) */
	uint32_t tex_sizeinfo2;		/* PPP fragment PDS SIZEINFO2 (0x00800000) */
	/* 9.32: a second texture (same size), its image + sampler state DMA'd to shared 8..15 (needs SIZEINFO2 2) */
	const uint32_t *tex2;
	int tex2_packed;		/* iOS's layout (9.33): images at shared 0 / 4, one sampler at 8 */
	int tex_linear;			/* 9.32: linear texels (pitch tex_w * 4) and the linear image words */
	/* filled by g4pr_build */
	struct g4p_buf code, data, scratch, rt, zbuf, texbuf;
	uint32_t ta[0x580 / 4], td[0x8c0 / 4];
};

/* buffers, programs, stream and both command bodies */
int g4pr_build(struct g4p_dev *d, struct g4pr_pass *p);
/* SUBMIT_RENDER: 0 done (status in *status: 0 ok, 1 TA, 2 3D did not finish) */
int g4pr_submit(struct g4p_dev *d, struct g4pr_pass *p, uint32_t *status, uint32_t *elapsed_us);
/* 9.17: new vertex data for a built pass (same count or fewer, same vcol layout) */
void g4pr_set_verts(struct g4pr_pass *p, const float (*verts)[4], const float (*vcol)[4], unsigned n);
/* pixel (x, y) of the twiddled target (Morton order, y in the low bit, 8.87) */
uint32_t g4pr_pixel(const struct g4pr_pass *p, unsigned x, unsigned y);
void g4pr_free(struct g4p_dev *d, struct g4pr_pass *p);
#endif
