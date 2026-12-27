// Fog in front of a surface, a particle or the background, evaluated where they are shaded, so that blended ones get the fog
// that lies before each of them. Needs u_LinearSampler (set 0, binding 9) declared before it.
#ifndef SUEVITE_FOG_APPLY_GLSL
#define SUEVITE_FOG_APPLY_GLSL

#include "HeightFog.glsl"

// rgb: the average light scattered towards the camera from there to the far side of each slice (FogIntegrate.comp).
layout(set = 0, binding = 15) uniform texture3D u_FogVolume;

bool HasFog()
{
	return u_View.FogColor.w > 0.5;
}

// rgb: light the fog adds, a: what it hides of the point behind it.
vec4 EvaluateFog(vec3 worldPosition, vec2 fragCoord)
{
	float viewDepth = -(u_View.View * vec4(worldPosition, 1.0)).z;
	FogRay ray = MakeFogRay(worldPosition, viewDepth);
	vec3 light = FogUnshadowedLight(ray.Direction, 1.0);
	vec4 fog;
	if (u_View.FogColor.w == FOG_VOLUMETRIC)
	{
		// The volume holds light alone. Opacity is exact for the pixel, so the grid shows only where light changes.
		float depth = max(viewDepth - u_View.FogVolume.x, 0.0);
		float inside = ray.Length * min(u_View.FogVolume.y / max(depth, 1e-5), 1.0);
		float slice = FogSliceCoordinate(min(depth, u_View.FogVolume.y)) - 0.5 / float(textureSize(sampler3D(u_FogVolume, u_LinearSampler), 0).z);
		vec3 average = textureLod(sampler3D(u_FogVolume, u_LinearSampler), vec3(fragCoord / u_View.ViewportSize.xy, slice), 0.0).rgb;
		float nearOpacity = FogOpacity(FogOpticalDepth(ray.Start, ray.Direction, 0.0, inside));
		float farOpacity = (1.0 - nearOpacity) * FogOpacity(FogOpticalDepth(ray.Start, ray.Direction, inside, ray.Length));
		fog = vec4(average * nearOpacity + light * farOpacity, nearOpacity + farOpacity);
	}
	else
	{
		float opacity = FogOpacity(FogOpticalDepth(ray.Start, ray.Direction, 0.0, ray.Length));
		fog = vec4(light * opacity, opacity);
	}
	return fog.a > u_View.FogLimits.x ? fog * (u_View.FogLimits.x / fog.a) : fog;
}

// A premultiplied color behind the fog. What shows through it has had its own fog, which this one is part of.
vec4 ApplyFog(vec4 color, vec3 worldPosition, vec2 fragCoord)
{
	if (!HasFog())
		return color;
	vec4 fog = EvaluateFog(worldPosition, fragCoord);
	return vec4(color.rgb * (1.0 - fog.a) + fog.rgb * color.a, color.a);
}

#endif
