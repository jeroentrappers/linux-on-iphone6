/* host test: the C encoder against the Python one (tools/g4pisa/g4pasm.py), via files written by a helper */
#include <stdio.h>
#include <string.h>
#include "g4pasm.h"
int main(int argc, char **argv)
{
	uint8_t out[4096];
	struct g4p_prog ops = { .n = 0 };
	g4pasm_op_imm(&ops, "add", 0x1000);
	g4pasm_op_imm(&ops, "xor", 0x5555aaaa);
	for (unsigned n = 1; n <= 64; n <<= 1) {
		int len = g4pasm_grid_map(n, &ops, out, sizeof(out));
		char path[512]; snprintf(path, sizeof(path), "%s/map-%u.bin", argv[1], n);
		FILE *f = fopen(path, "wb"); if (!f || len < 0) return 1; fwrite(out, 1, len, f); fclose(f);
		len = g4pasm_grid_1d(n, &ops, out, sizeof(out));
		snprintf(path, sizeof(path), "%s/1d-%u.bin", argv[1], n);
		f = fopen(path, "wb"); fwrite(out, 1, len, f); fclose(f);
	}
	return 0;
}
