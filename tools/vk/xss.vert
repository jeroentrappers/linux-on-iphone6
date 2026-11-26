#version 450
// G4PVK_TRI=S: a vertex-shader store to a storage buffer (9.69: the store encoding outside compute, apart from
// transform feedback's push-constant block): v[vertex] = 0x1000 + vertex
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main() { b.v[gl_VertexIndex] = 0x1000u + uint(gl_VertexIndex); gl_Position = vec4(pos.xy * 0.5 + 0.25, pos.z, pos.w); }
