#version 450
layout(location = 0) in vec4 v_colour;
layout(location = 0) out vec4 col;
void main()
{
	if (gl_FragCoord.x < -1.0)
		discard;
	col = vec4(0.0, 1.0, 0.0, 1.0);
}
