#version 450
// Interpolated vertex colour; blending (src alpha, 1 - src alpha) is set by the renderer.
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 o_color;

void main()
{
	o_color = v_color;
}
