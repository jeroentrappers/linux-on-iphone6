#version 450
// G4PVK_TRI=S G4PVK_VL=2 (9.69): vertex-stage loops / loads (Vulkan synchronization *_read_*_vertex hung the TA).
// 1: a loop of stores; 2: one load; 3: loads in a loop. b.v starts as 0x5a5a5a5a.
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	uint vid = uint(gl_VertexIndex);
	b.v[16u + vid] = b.v[64u + vid] + vid;
	gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w);
}
