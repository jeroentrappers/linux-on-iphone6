#version 450
/* g4pvk G4PVK_MSAA=2 (re/MSAA-A8.md): the pixel position as the colour (R = x, G = y, B = 255), to find each sample's place in a stored 4x surface */
layout(location = 0) out vec4 col;
void main() { col = vec4(floor(gl_FragCoord.x) / 255.0, floor(gl_FragCoord.y) / 255.0, 1.0, 1.0); }
