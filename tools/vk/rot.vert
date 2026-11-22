#version 450
layout(location = 0) in vec4 pos;
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 v_colour;
layout(push_constant) uniform PC { vec4 m; } pc;
void main()
{
	gl_Position = vec4(pos.x * pc.m.x + pos.y * pc.m.y, pos.x * pc.m.z + pos.y * pc.m.w, pos.z, pos.w);
	v_colour = colour;
}
