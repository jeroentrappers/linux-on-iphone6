#version 450
layout(location = 0) in vec4 pos;
void main() {
   float x = float(gl_VertexIndex) * 0.5 - 0.5;
   float y = gl_VertexIndex == 2 ? 0.5 : -0.5;
   gl_Position = vec4(x, y, pos.z, 1.0);
}
