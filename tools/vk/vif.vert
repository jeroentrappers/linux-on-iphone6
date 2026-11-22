#version 450
layout(location = 0) in vec4 pos;
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 v_colour;
void main()
{
	/* vertex control flow: red, green, then blue from a loop (2 x 0.45) */
	vec4 c = vec4(0.0, 0.0, 0.0, 1.0);
	if (gl_VertexIndex == 0)
		c.r = 1.0;
	else if (gl_VertexIndex == 1)
		c.g = 1.0;
	else
		for (int k = 0; k < gl_VertexIndex; k++)
			c.b += 0.45;
	gl_Position = pos;
	v_colour = c;
}
