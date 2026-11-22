#version 450
layout(location = 0) in vec4 pos;
layout(location = 1) in vec4 colour;
layout(location = 0) out vec3 v_colour;
void main() { gl_Position = pos; v_colour = colour.rgb; }
