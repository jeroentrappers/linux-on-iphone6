#version 450
// G4PVK_TRI=S G4PVK_VL=12 G4PVK_N=n (9.69): the CTS vertex-stage image copy with buffers: N = v[125] (set by the host),
// for y, x < N: two words from src (word 128 + 2 (y N + x)) to dst (word 128 + 2 N N + 2 (y N + x)), memory footprint
// as the 128 x 128 rgba16ui images (16 KiB texels of 8 bytes each way)
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint n = b.v[125], src = 128u, dst = 128u + 2u * n * n;
	for (uint y = 0u; y < n; y++)
		for (uint x = 0u; x < n; x++) {
			uint i = 2u * (y * n + x);
			b.v[dst + i] = b.v[src + i];
			b.v[dst + i + 1u] = b.v[src + i + 1u];
		}
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
