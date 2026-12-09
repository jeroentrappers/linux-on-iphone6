#version 450
// g4pvkfs: a fragment-shader store to a storage buffer, v[y * 64 + x] = 0x1000 + that index, and the colour
layout(location = 0) out vec4 col;
layout(set = 0, binding = 0, std430) buffer B { uint v[]; } b;
void main()
{
	const uint i = uint(gl_FragCoord.y) * 64u + uint(gl_FragCoord.x);
	b.v[i] = 0x1000u + i;
	col = vec4(1.0, 0.5, 0.25, 1.0);
}
