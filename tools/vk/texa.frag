#version 450
// G4PVK_TRI=A: the TRI=5 quad from layer 1 of a two-layer 2D array (layer 1 has red and green swapped), 9.69
layout(set = 0, binding = 0) uniform sampler2DArray t;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 col;
void main() { col = texture(t, vec3(v_uv, 1.0)); }
