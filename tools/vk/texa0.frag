#version 450
// G4PVK_TRI=A with G4PVK_LAYER0=1: layer 0 of the two-layer 2D array (the unswapped pattern), 9.69
layout(set = 0, binding = 0) uniform sampler2DArray t;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 col;
void main() { col = texture(t, vec3(v_uv, 0.0)); }
