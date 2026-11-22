#version 450
layout(location = 0) in vec4 pos;
layout(set = 0, binding = 0) uniform U { vec2 scale; vec2 offset; } u;
void main() { gl_Position = vec4(pos.xy * u.scale + u.offset, pos.z, pos.w); }
