#version 450
// G4PVK_TRI=S G4PVK_VL=8 (9.69): a branch body over 254 bytes (48 stores), the skip past it a long offset
// (pco_apple.c enc_skip_patch: the layout beyond 254 bytes was unverified). 8: taken (v[127] == 0x5a5a5a5a), 9: not
// taken (the stores must not happen). After it v[15] = 0x4000 + vid (the code after the long skip runs).
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	if (b.v[127] == 0x5a5a5a5au) {
		b.v[16u + 0] = 0x3000u + 0u + vid * 0x5a5a5a5au;
		b.v[16u + 1] = 0x3000u + 1u + vid * 0x5a5a5a5au;
		b.v[16u + 2] = 0x3000u + 2u + vid * 0x5a5a5a5au;
		b.v[16u + 3] = 0x3000u + 3u + vid * 0x5a5a5a5au;
		b.v[16u + 4] = 0x3000u + 4u + vid * 0x5a5a5a5au;
		b.v[16u + 5] = 0x3000u + 5u + vid * 0x5a5a5a5au;
		b.v[16u + 6] = 0x3000u + 6u + vid * 0x5a5a5a5au;
		b.v[16u + 7] = 0x3000u + 7u + vid * 0x5a5a5a5au;
		b.v[16u + 8] = 0x3000u + 8u + vid * 0x5a5a5a5au;
		b.v[16u + 9] = 0x3000u + 9u + vid * 0x5a5a5a5au;
		b.v[16u + 10] = 0x3000u + 10u + vid * 0x5a5a5a5au;
		b.v[16u + 11] = 0x3000u + 11u + vid * 0x5a5a5a5au;
		b.v[16u + 12] = 0x3000u + 12u + vid * 0x5a5a5a5au;
		b.v[16u + 13] = 0x3000u + 13u + vid * 0x5a5a5a5au;
		b.v[16u + 14] = 0x3000u + 14u + vid * 0x5a5a5a5au;
		b.v[16u + 15] = 0x3000u + 15u + vid * 0x5a5a5a5au;
		b.v[16u + 16] = 0x3000u + 16u + vid * 0x5a5a5a5au;
		b.v[16u + 17] = 0x3000u + 17u + vid * 0x5a5a5a5au;
		b.v[16u + 18] = 0x3000u + 18u + vid * 0x5a5a5a5au;
		b.v[16u + 19] = 0x3000u + 19u + vid * 0x5a5a5a5au;
		b.v[16u + 20] = 0x3000u + 20u + vid * 0x5a5a5a5au;
		b.v[16u + 21] = 0x3000u + 21u + vid * 0x5a5a5a5au;
		b.v[16u + 22] = 0x3000u + 22u + vid * 0x5a5a5a5au;
		b.v[16u + 23] = 0x3000u + 23u + vid * 0x5a5a5a5au;
		b.v[16u + 24] = 0x3000u + 24u + vid * 0x5a5a5a5au;
		b.v[16u + 25] = 0x3000u + 25u + vid * 0x5a5a5a5au;
		b.v[16u + 26] = 0x3000u + 26u + vid * 0x5a5a5a5au;
		b.v[16u + 27] = 0x3000u + 27u + vid * 0x5a5a5a5au;
		b.v[16u + 28] = 0x3000u + 28u + vid * 0x5a5a5a5au;
		b.v[16u + 29] = 0x3000u + 29u + vid * 0x5a5a5a5au;
		b.v[16u + 30] = 0x3000u + 30u + vid * 0x5a5a5a5au;
		b.v[16u + 31] = 0x3000u + 31u + vid * 0x5a5a5a5au;
		b.v[16u + 32] = 0x3000u + 32u + vid * 0x5a5a5a5au;
		b.v[16u + 33] = 0x3000u + 33u + vid * 0x5a5a5a5au;
		b.v[16u + 34] = 0x3000u + 34u + vid * 0x5a5a5a5au;
		b.v[16u + 35] = 0x3000u + 35u + vid * 0x5a5a5a5au;
		b.v[16u + 36] = 0x3000u + 36u + vid * 0x5a5a5a5au;
		b.v[16u + 37] = 0x3000u + 37u + vid * 0x5a5a5a5au;
		b.v[16u + 38] = 0x3000u + 38u + vid * 0x5a5a5a5au;
		b.v[16u + 39] = 0x3000u + 39u + vid * 0x5a5a5a5au;
		b.v[16u + 40] = 0x3000u + 40u + vid * 0x5a5a5a5au;
		b.v[16u + 41] = 0x3000u + 41u + vid * 0x5a5a5a5au;
		b.v[16u + 42] = 0x3000u + 42u + vid * 0x5a5a5a5au;
		b.v[16u + 43] = 0x3000u + 43u + vid * 0x5a5a5a5au;
		b.v[16u + 44] = 0x3000u + 44u + vid * 0x5a5a5a5au;
		b.v[16u + 45] = 0x3000u + 45u + vid * 0x5a5a5a5au;
		b.v[16u + 46] = 0x3000u + 46u + vid * 0x5a5a5a5au;
		b.v[16u + 47] = 0x3000u + 47u + vid * 0x5a5a5a5au;
	}
	b.v[12u + vid] = 0x4000u + vid;
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
