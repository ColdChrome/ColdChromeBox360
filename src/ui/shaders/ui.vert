#version 450
// ColdChromeBox360 2D UI: positions arrive in NDC from the CPU tessellator (src/ui/renderer.c),
// with a straight-alpha RGBA colour per vertex.
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 0) out vec4 v_color;

void main()
{
	gl_Position = vec4(a_position, 0.0, 1.0);
	v_color = a_color;
}
