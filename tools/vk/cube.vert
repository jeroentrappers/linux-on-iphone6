#version 450
layout(location = 0) in vec4 pos;
layout(location = 1) in vec4 uv;
layout(location = 0) out vec2 v_uv;
layout(push_constant) uniform PC { mat4 mvp; } pc;
void main() { gl_Position = pc.mvp * pos; v_uv = uv.xy; }
