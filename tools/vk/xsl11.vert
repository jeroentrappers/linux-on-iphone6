#version 450
// G4PVK_TRI=S G4PVK_VL=11 (9.69): an integer multiply of two variables in a vertex shader (image addresses: y * stride;
// G4P_NOIMUL=1 stopped the CTS vertex-stage image hang): v[16 + vid] = v[64 + vid] * (v[126] & 0xff + vid + 1)
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	b.v[16u + vid] = b.v[64u + vid] * ((b.v[126] & 0xffu) + vid + 1u);
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
