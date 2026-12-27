// What the passes of screen-space reflections share. Pixels are those of the rendered area, from its top left corner.
#ifndef SUEVITE_SCREEN_REFLECTIONS_GLSL
#define SUEVITE_SCREEN_REFLECTIONS_GLSL

#include "Common.glsl"

layout(set = 0, binding = 4) uniform texture2D u_ColorChain; // ReflectionChain.comp
layout(set = 0, binding = 5) uniform texture2D u_DepthChain;
layout(set = 0, binding = 6) uniform texture2D u_Normals;    // view space
layout(set = 0, binding = 7) uniform texture2D u_Reflection; // PBRPass.glsl: o_Reflection
layout(set = 0, binding = 9) uniform sampler u_LinearSampler;
layout(set = 0, binding = 11) uniform sampler u_PointSampler;

#define SSR_MAX_DISTANCE u_View.ScreenReflections.x
#define SSR_THICKNESS u_View.ScreenReflections.y
#define SSR_MAX_ROUGHNESS u_View.ScreenReflections.z
#define SSR_STEPS u_View.ScreenReflections.w

bool IsOrthographic()
{
	return u_View.ClusterDepths.z > 0.5;
}

vec3 ViewPosition(vec2 pixel, float depth)
{
	vec2 uv = pixel / u_View.ViewportSize.xy;
	vec4 position = u_View.InverseProjection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
	return position.xyz / position.w;
}

// xy: pixel, z: depth. Straight lines stay straight in all three.
vec3 ScreenPosition(vec3 position)
{
	vec4 clip = u_View.Projection * vec4(position, 1.0);
	vec3 ndc = clip.xyz / clip.w;
	return vec3((ndc.xy * vec2(0.5, -0.5) + 0.5) * u_View.ViewportSize.xy, ndc.z);
}

// Meters in front of the camera.
float ViewDepth(float depth)
{
	float near = u_View.CameraClip.x, far = u_View.CameraClip.y;
	return IsOrthographic() ? near + depth * (far - near) : near * far / (far - depth * (far - near));
}

float DepthAt(ivec2 pixel)
{
	return texelFetch(sampler2D(u_DepthChain, u_PointSampler), pixel, 0).r;
}

// How many pixels a meter is, that far in front of the camera.
float PixelsPerMeter(float viewDepth)
{
	float scale = u_View.Projection[1][1] * 0.5 * u_View.ViewportSize.y;
	return IsOrthographic() ? scale : scale / max(viewDepth, 1e-4);
}

#endif
