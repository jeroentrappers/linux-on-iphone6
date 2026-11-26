#version 450
// G4PVK_TRI=S G4PVK_VL=6 (9.69): stores inside a vertex-stage loop with a trip count from memory (91, v starting as
// 0x5a5a5a5a): v[16 + vid * 16 + (i & 15)] = v[64 + (i & 31)] + i, as the CTS synchronization *_read_*_vertex copy
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	uint n = (b.v[127] & 0xffu) + 1u;
	for (uint i = 0u; i < n; i++)
		b.v[16u + vid * 16u + (i & 15u)] = b.v[64u + (i & 31u)] + i;
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
