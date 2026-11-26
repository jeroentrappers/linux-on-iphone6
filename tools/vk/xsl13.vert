#version 450
// G4PVK_TRI=S G4PVK_VL=13 (9.69): a vertex-stage loop with a trip count from memory ((v[127] & 0xfffffu) + 1, v starting
// as 0x5a5a5a5a), loads inside: v[16 + vid] = the sum of v[64 + (i & 31)]
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	uint n = (b.v[127] & 0xfffffu) + 1u, s = vid;
	for (uint i = 0u; i < n; i++)
		s += b.v[64u + (i & 31u)];
	b.v[16u + vid] = s;
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
