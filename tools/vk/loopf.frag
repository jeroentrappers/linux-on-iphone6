#version 450
layout(location = 0) in vec4 v_colour;
layout(location = 0) out vec4 col;
void main()
{
	/* g = 0.1 per step, b * 8 steps */
	float s = 0.0;
	int n = int(v_colour.b * 8.0);
	for (int k = 0; k < n; k++)
		s += 0.1;
	col = vec4(v_colour.r, s, v_colour.b, 1.0);
}
