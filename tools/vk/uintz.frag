#version 450
// G4PVK_TRI=Q with G4PVK_NEGZERO=1: edge bit patterns (-0.0, +inf, -inf, the smallest negative denormal), 9.69
layout(location = 0) out uvec4 col;
void main() { col = uvec4(0x80000000u, 0x7f800000u, 0xff800000u, 0x80000001u); }
