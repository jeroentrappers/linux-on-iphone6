#version 450
// G4PVK_TRI=D: TRI=T with a signed division (imul_high on the A8) (64x64 target over a 16x16 texture: 4 pixels per texel), 9.69
layout(set = 0, binding = 0) uniform sampler2D t;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 col;
void main() { col = texelFetch(t, ivec2(gl_FragCoord.xy) / 4, 0); }
