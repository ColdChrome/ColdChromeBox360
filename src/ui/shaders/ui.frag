#version 450
// Everything samples the one UI atlas (src/ui/atlas.c): solid shapes hit its opaque white block,
// text and icons their coverage (white RGB, alpha = coverage), glows the blurred sprites. So the
// vertex colour times the texel is the final straight-alpha colour; blending is (src alpha,
// 1 - src alpha), set by the renderer.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_atlas;

void main()
{
	o_color = v_color * texture(u_atlas, v_uv);
}
