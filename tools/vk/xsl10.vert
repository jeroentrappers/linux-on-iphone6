#version 450
// G4PVK_TRI=S G4PVK_VL=10 (9.69): register shifts in a vertex-stage loop (image addresses: the stride is a bitfield
// extract, lowered to shifts by a register): v[16 + vid] = vid + the sum over i < 91 of (v[64 + (i & 31)] >> (i & 7)) & 0xff
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	uint n = (b.v[127] & 0xffu) + 1u, s = vid;
	for (uint i = 0u; i < n; i++)
		s += (b.v[64u + (i & 31u)] >> (i & 7u)) & 0xffu;
	b.v[16u + vid] = s;
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
