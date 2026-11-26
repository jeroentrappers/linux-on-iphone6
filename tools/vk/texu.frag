#version 450
// G4PVK_TRI=I: the TRI=T quad through a usampler2D (integer textures: G4PVK_FMT=rgba8ui etc.), values / 255, 9.69
layout(set = 0, binding = 0) uniform usampler2D t;
layout(location = 0) out vec4 col;
void main() { col = vec4(texelFetch(t, ivec2(gl_FragCoord.xy) >> 2, 0)) / 255.0; }
