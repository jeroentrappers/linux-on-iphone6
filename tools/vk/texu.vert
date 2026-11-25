#version 450
// G4PVK_UVEC=1/2: Zink's blit vertex shape: uvec4 attributes, float bits reinterpreted, point size written (9.69)
layout(location = 0) in uvec4 pos;
layout(location = 1) in uvec4 uv;
layout(location = 0) out vec2 v_uv;
void main() { gl_Position = uintBitsToFloat(pos); v_uv = uintBitsToFloat(uv.xy); gl_PointSize = 1.0; }
