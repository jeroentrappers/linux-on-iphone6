#version 450
layout(location = 0) in vec4 v_colour;
layout(location = 0) out vec4 col;
void main()
{
	col = v_colour;
	if (v_colour.r < 0.25)
		col.r = 1.0;
	else
		col.g = 0.0;
}
