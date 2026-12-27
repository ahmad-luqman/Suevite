#version 450
// Puts what the rays met in the place of what the surfaces reflected of their probe or the sky, as far as it is to be trusted.
// Rough surfaces take the average of the rays around them, or a sharp line would part those that met something from the others.
#include "ScreenReflections.glsl"

layout(set = 0, binding = 8) uniform texture2D u_Specular; // PBRPass.glsl: o_Specular
layout(set = 0, binding = 10) uniform texture2D u_Light;   // ReflectionTrace.frag
layout(set = 0, binding = 12) uniform texture2D u_Radius;

layout(location = 0) out vec4 o_Color;

#define MAX_RADIUS 12.0

void main()
{
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	vec4 reflection = texelFetch(sampler2D(u_Reflection, u_PointSampler), pixel, 0);
	if (reflection.a <= 0.0 || reflection.a >= SSR_MAX_ROUGHNESS)
		discard;
	vec4 light = texelFetch(sampler2D(u_Light, u_PointSampler), pixel, 0);
	float radius = min(texelFetch(sampler2D(u_Radius, u_PointSampler), pixel, 0).r, MAX_RADIUS);
	if (radius >= 0.5)
	{
		vec3 position = ViewPosition(gl_FragCoord.xy, DepthAt(pixel));
		vec3 normal = normalize(texelFetch(sampler2D(u_Normals, u_PointSampler), pixel, 0).xyz);
		// Surfaces this close to the plane of this one are taken for the same.
		float tolerance = 2.0 * radius / PixelsPerMeter(-position.z);
		float weights = 1.0;
		// A spiral that covers the disk evenly.
		const int count = 12;
		for (int i = 0; i < count; i++)
		{
			float angle = float(i) * 2.39996323;
			vec2 offset = vec2(cos(angle), sin(angle)) * sqrt((float(i) + 0.5) / float(count)) * radius;
			ivec2 neighbor = ivec2(floor(gl_FragCoord.xy + offset));
			if (any(lessThan(neighbor, ivec2(0))) || any(greaterThanEqual(neighbor, ivec2(u_View.ViewportSize.xy))))
				continue;
			float roughness = texelFetch(sampler2D(u_Reflection, u_PointSampler), neighbor, 0).a;
			vec3 there = ViewPosition(vec2(neighbor) + 0.5, DepthAt(neighbor));
			vec3 facing = texelFetch(sampler2D(u_Normals, u_PointSampler), neighbor, 0).xyz;
			if (abs(roughness - reflection.a) > 0.1 || dot(facing, normal) < 0.9 || abs(dot(there - position, normal)) > tolerance * 0.25)
				continue;
			light += texelFetch(sampler2D(u_Light, u_PointSampler), neighbor, 0);
			weights += 1.0;
		}
		light /= weights;
	}
	if (light.a <= 0.0)
		discard;
	vec4 color = texelFetch(sampler2D(u_ColorChain, u_PointSampler), pixel, 0);
	vec3 specular = texelFetch(sampler2D(u_Specular, u_PointSampler), pixel, 0).rgb;
	// The rest of the color cannot be negative, only rounded.
	o_Color = vec4(max(color.rgb + light.rgb * specular * specular - reflection.rgb * light.a, vec3(0.0)), color.a);
}
