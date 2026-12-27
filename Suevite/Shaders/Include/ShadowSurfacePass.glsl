// Compiled only at run time, with a surface shader (see Surface.glsl); the built-in materials use ShadowMasked.
#define SUEVITE_SHADOW_PASS
#include "Common.glsl"
#include "Surface.glsl"

layout(location = 0) in vec3 v_WorldPosition;
layout(location = 1) in vec3 v_Normal;
layout(location = 2) in vec4 v_Tangent;
layout(location = 3) in vec2 v_TexCoord;
layout(location = 4) flat in uvec2 v_InstanceIndices;
layout(location = 5) in vec2 v_TexCoord1;

void main()
{
	MaterialData material = u_Materials.Materials[v_InstanceIndices.x];
	Surface surface = EvaluateCustomSurface(material, v_InstanceIndices.x, v_Normal, v_Tangent, v_TexCoord, v_TexCoord1, v_WorldPosition, gl_FrontFacing);
	if (surface.Alpha < material.Params.z)
		discard;
}
