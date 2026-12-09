#version 450
// g4pvkfs G4PVKFS_IMAGE=1: the same through imageStore into an R32UI storage image (64 x 64)
layout(location = 0) out vec4 col;
layout(set = 0, binding = 1, r32ui) uniform writeonly uimage2D img;
void main()
{
	const ivec2 p = ivec2(gl_FragCoord.xy);
	imageStore(img, p, uvec4(0x1000u + uint(p.y * 64 + p.x)));
	col = vec4(1.0, 0.5, 0.25, 1.0);
}
