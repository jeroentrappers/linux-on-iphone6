#version 450
layout(location = 0) out vec4 col;
layout(set = 0, binding = 0) uniform U { vec4 c; } u;
void main() { col = u.c; }
