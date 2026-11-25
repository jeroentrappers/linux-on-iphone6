#version 450
// G4PVK_NP=1: a noperspective vec3 varying, as Zink's blit (9.69)
layout(location = 0) in vec4 pos;
layout(location = 1) in vec4 uv;
layout(location = 0) noperspective out vec3 v_uv;
void main() { gl_Position = pos; v_uv = vec3(uv.xy, 0.0); }
