#version 450
// g4pvkfs: a full-screen triangle from the vertex index, no vertex buffer
void main() { gl_Position = vec4(float((gl_VertexIndex & 1) * 4 - 1), float((gl_VertexIndex & 2) * 2 - 1), 0.0, 1.0); }
