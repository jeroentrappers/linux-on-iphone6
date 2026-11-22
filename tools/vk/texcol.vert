#version 450
layout(location = 0) in vec4 pos;
layout(location = 1) in vec4 colour;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_colour;
void main() { gl_Position = pos; v_uv = pos.xy * 0.5 + 0.5; v_colour = colour; }
