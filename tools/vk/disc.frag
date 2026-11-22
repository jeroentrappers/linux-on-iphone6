#version 450
layout(location = 0) in vec4 v_colour;
layout(location = 0) out vec4 col;
void main()
{
	if (v_colour.r < 0.3)
		discard;
	col = v_colour;
}
