#version 450
// G4PVK_TRI=S G4PVK_VL=7 (9.69): nested vertex-stage loops (91 x 91, trip counts from memory), a load and a store in
// the inner one, as the CTS 2D image copy: v[16 + vid * 16 + (x & 15)] = v[64 + (y & 31)] + x
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	uint n = (b.v[127] & 0xffu) + 1u;
	for (uint y = 0u; y < n; y++)
		for (uint x = 0u; x < n; x++)
			b.v[16u + vid * 16u + (x & 15u)] = b.v[64u + (y & 31u)] + x;
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
