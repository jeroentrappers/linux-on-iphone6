#version 450
layout(set = 0, binding = 0) uniform sampler2D t;
layout(location = 0) noperspective in vec3 v_uv;
layout(location = 0) out vec4 col;
void main() { col = texture(t, v_uv.xy); }
