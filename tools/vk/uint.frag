#version 450
// G4PVK_TRI=Q: known integer bits per channel, for 32-bit integer / float targets (9.69)
layout(location = 0) out uvec4 col;
void main() { col = uvec4(0x12345678u, 0x9abcdef0u, 0x0f1e2d3cu, 0x4b5a6978u); }
