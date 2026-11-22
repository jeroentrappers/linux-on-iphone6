#version 450
layout(location = 0) in vec4 pos;
layout(push_constant) uniform PC { vec2 scale; vec2 offset; } pc;
void main() { gl_Position = vec4(pos.xy * pc.scale + pc.offset, pos.z, pos.w); }
