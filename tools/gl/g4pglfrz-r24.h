/* random.24's 10 iterations, from the phone's dEQP log (all pass there) */
static const struct r24it { int sten, dep; struct { GLenum func; int ref; unsigned cmask; GLenum sf, df, dp; unsigned wmask; } f[2]; GLenum dfunc; float dval; int dwrite, back; } r24its[10] = {
	{ 1, 1, { { GL_GEQUAL, 149, 0x9e200b02, GL_DECR_WRAP, GL_ZERO, GL_INCR_WRAP, 0x78cabc8e }, { GL_GEQUAL, 61, 0x22812ed5, GL_KEEP, GL_INVERT, GL_INCR, 0x56181096 } }, GL_NEVER, 0.8f, 1, 0 },
	{ 1, 1, { { GL_LESS, 150, 0x7e3d334e, GL_ZERO, GL_INCR, GL_ZERO, 0x5568cbb4 }, { GL_NOTEQUAL, 144, 0xc8a9591e, GL_REPLACE, GL_INVERT, GL_INCR, 0xa7baa895 } }, GL_NEVER, -1.0f, 1, 1 },
	{ 1, 1, { { GL_GEQUAL, 76, 0x6836f3ab, GL_INVERT, GL_REPLACE, GL_DECR_WRAP, 0xc50b128d }, { GL_GREATER, 81, 0x4c8793b2, GL_INVERT, GL_KEEP, GL_DECR, 0x4be19c47 } }, GL_LEQUAL, 1.0f, 0, 0 },
	{ 1, 1, { { GL_NEVER, 7, 0xca647a7f, GL_ZERO, GL_INVERT, GL_KEEP, 0xef2ec3c9 }, { GL_GEQUAL, 216, 0x05e3ac7b, GL_DECR_WRAP, GL_KEEP, GL_DECR_WRAP, 0x8e5d57aa } }, GL_ALWAYS, -1.0f, 1, 1 },
	{ 0, 1, { { GL_ALWAYS, 0, 0, GL_KEEP, GL_KEEP, GL_KEEP, 0 }, { GL_ALWAYS, 0, 0, GL_KEEP, GL_KEEP, GL_KEEP, 0 } }, GL_NEVER, -0.4f, 1, 0 },
	{ 1, 1, { { GL_NOTEQUAL, 218, 0x65d7c72b, GL_REPLACE, GL_INCR_WRAP, GL_ZERO, 0xb429d004 }, { GL_GREATER, 29, 0x40c3aa93, GL_DECR_WRAP, GL_REPLACE, GL_KEEP, 0xb608193e } }, GL_EQUAL, -0.4f, 0, 0 },
	{ 1, 0, { { GL_NEVER, 184, 0xbf8bdc4d, GL_ZERO, GL_DECR_WRAP, GL_REPLACE, 0x7265db92 }, { GL_GREATER, 118, 0x3548954d, GL_INCR, GL_INVERT, GL_REPLACE, 0x11f66c85 } }, GL_ALWAYS, 0.0f, 0, 0 },
	{ 1, 0, { { GL_LESS, 258, 0x5dcb07fb, GL_KEEP, GL_DECR, GL_DECR_WRAP, 0xba9b3fc4 }, { GL_LESS, 54, 0x3da61733, GL_DECR_WRAP, GL_INCR_WRAP, GL_DECR_WRAP, 0xb66107ba } }, GL_ALWAYS, 0.0f, 0, 0 },
	{ 1, 1, { { GL_LESS, 16, 0x56e66645, GL_DECR, GL_INCR, GL_DECR, 0x96af6fab }, { GL_LESS, 7, 0x347d0eec, GL_REPLACE, GL_INCR_WRAP, GL_REPLACE, 0x1f869484 } }, GL_LEQUAL, -0.6f, 0, 1 },
	{ 1, 0, { { GL_LESS, 132, 0xc9f0e8f7, GL_DECR, GL_KEEP, GL_INCR, 0xe95ef019 }, { GL_GEQUAL, 168, 0x4f13eae3, GL_DECR_WRAP, GL_INVERT, GL_REPLACE, 0x881c024e } }, GL_ALWAYS, 0.0f, 0, 1 },
};
