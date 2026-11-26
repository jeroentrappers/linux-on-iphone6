#version 450
// G4PVK_TRI=S with G4PVK_PC144=1: the push constants at bytes 144 / 148 (where the driver's transform feedback block
// lives, PVR_APPLE_XFB_OFFSET) stored by the vertex shader: v[3] = pc.a, v[4] = pc.b
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
layout(push_constant) uniform P { layout(offset = 144) uint a; uint c; } pc;
void main() { b.v[gl_VertexIndex] = 0x1000u + uint(gl_VertexIndex); b.v[3] = pc.a; b.v[4] = pc.c;
              gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w); }
