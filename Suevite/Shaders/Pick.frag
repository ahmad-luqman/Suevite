#version 450
#include "Common.glsl"
#include "Material.glsl"
#ifdef SUEVITE_SURFACE_SHADER
#include "Surface.glsl"
#endif
layout(location = 3) in vec2 v_TexCoord;
layout(location = 4) flat in uvec2 v_InstanceIndices;
layout(location = 0) out uint o_EntityId;
const float MinimumPickOpacity = 0.1;
layout(location = 5) in vec2 v_TexCoord1;
#ifdef SUEVITE_SURFACE_SHADER
layout(location = 0) in vec3 v_WorldPosition;
layout(location = 1) in vec3 v_Normal;
layout(location = 2) in vec4 v_Tangent;
#endif

void main()
{
	MaterialData material = u_Materials.Materials[v_InstanceIndices.x];
#ifdef SUEVITE_SURFACE_SHADER
	float alpha = EvaluateCustomSurface(material, v_InstanceIndices.x, v_Normal, v_Tangent, v_TexCoord, v_TexCoord1, v_WorldPosition, gl_FrontFacing).Alpha;
#else
	float alpha = MaterialAlpha(material, v_TexCoord, v_TexCoord1);
#endif
	// Blended surfaces below 10% opacity do not intercept editor clicks.
	if (alpha < MinimumPickOpacity)
		discard;
	o_EntityId = v_InstanceIndices.y;
}
