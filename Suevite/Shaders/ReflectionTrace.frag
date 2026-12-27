#version 450
// Follows each pixel's mirrored ray through the depths of the picture to what it meets there. The ray crosses empty blocks of
// pixels in one step, the larger the more of them there are. Nothing is random or remembered, so pictures repeat.
#include "ScreenReflections.glsl"

layout(location = 0) out vec4 o_Light;   // rgb: what the ray meets, times a: how far to trust it
layout(location = 1) out float o_Radius; // pixels over which the roughness blurs the reflection

vec3 SampleLevel(vec2 pixel, float level)
{
	float size = exp2(level);
	vec2 texel = clamp(pixel / size, vec2(0.5), ceil(u_View.ViewportSize.xy / size) - 0.5);
	return textureLod(sampler2D(u_ColorChain, u_LinearSampler), texel / vec2(textureSize(sampler2D(u_ColorChain, u_LinearSampler), int(level))), level).rgb;
}

vec3 SampleBlurred(vec2 pixel, float level)
{
	return mix(SampleLevel(pixel, floor(level)), SampleLevel(pixel, ceil(level)), fract(level));
}

void main()
{
	o_Light = vec4(0.0);
	o_Radius = 0.0;
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	float roughness = texelFetch(sampler2D(u_Reflection, u_PointSampler), pixel, 0).a;
	// Nothing there, or something that does not reflect.
	if (roughness <= 0.0 || roughness >= SSR_MAX_ROUGHNESS)
		return;
	vec3 position = ViewPosition(gl_FragCoord.xy, DepthAt(pixel));
	vec3 normal = normalize(texelFetch(sampler2D(u_Normals, u_PointSampler), pixel, 0).xyz);
	vec3 view = IsOrthographic() ? vec3(0.0, 0.0, -1.0) : normalize(position);
	if (dot(view, normal) >= 0.0)
		return;
	vec3 ray = reflect(view, normal);
	float lobe = roughness * roughness;
	// For pixels whose ray meets nothing: they still take part in the blur between those with and without a reflection.
	o_Radius = lobe * PixelsPerMeter(-position.z) * -position.z * 0.5;

	float reach = SSR_MAX_DISTANCE;
	float near = u_View.CameraClip.x;
	if (ray.z > 0.0)
		reach = min(reach, max(-position.z - near, 0.0) / ray.z * 0.99);
	vec3 start = ScreenPosition(position);
	vec3 delta = ScreenPosition(position + ray * reach) - start;
	if (max(abs(delta.x), abs(delta.y)) < 1.0)
		return;
	vec2 forward = vec2(delta.x < 0.0 ? -1.0 : 1.0, delta.y < 0.0 ? -1.0 : 1.0);
	delta.xy = forward * max(abs(delta.xy), vec2(1e-5));
	vec2 side = max(forward, vec2(0.0));
	// Along the ray from 0 at the surface to 1; it ends where it leaves the picture.
	vec2 ends = (side * u_View.ViewportSize.xy - start.xy) / delta.xy;
	float limit = min(min(ends.x, ends.y), 1.0);
	int top = textureQueryLevels(sampler2D(u_DepthChain, u_PointSampler)) - 1;

	vec2 own = (vec2(pixel) + side - start.xy) / delta.xy;
	float t = max(min(own.x, own.y), 0.0);
	int level = 0;
	bool found = false;
	vec2 place = vec2(0.0);
	vec3 there = vec3(0.0);
	float facing = 0.0, behind = 0.0;
	for (int i = int(SSR_STEPS); i > 0 && t < limit; i--)
	{
		// A little ahead, so that a place on the line between two cells is in the next one.
		vec2 ahead = clamp(start.xy + delta.xy * t + forward * 1e-3, vec2(0.0), u_View.ViewportSize.xy - 1.0);
		ivec2 cell = ivec2(ahead) >> level;
		float nearest = texelFetch(sampler2D(u_DepthChain, u_PointSampler), cell, level).r;
		vec2 borders = ((vec2(cell) + side) * exp2(float(level)) - start.xy) / delta.xy;
		float leave = max(min(min(borders.x, borders.y), limit), t);
		float enterDepth = start.z + delta.z * t;
		float leaveDepth = start.z + delta.z * leave;
		if (nearest >= 1.0 || max(enterDepth, leaveDepth) < nearest)
		{
			// In front of all that is in the cell.
			t = leave + 1e-7;
			level = min(level + 1, top);
			continue;
		}
		float meet = enterDepth < nearest ? clamp((nearest - start.z) / delta.z, t, leave) : t;
		if (level > 0)
		{
			t = meet;
			level--;
			continue;
		}
		behind = ViewDepth(start.z + delta.z * meet) - ViewDepth(nearest);
		if (behind <= SSR_THICKNESS)
		{
			place = start.xy + delta.xy * meet;
			there = ViewPosition(place, nearest);
			vec3 way = there - position;
			facing = -dot(normalize(texelFetch(sampler2D(u_Normals, u_PointSampler), cell, 0).xyz), ray);
			// Not the surface itself, and not the back of what the picture shows the front of.
			found = facing > 0.0 && dot(way, normal) > 0.01 * length(way);
			if (found)
				break;
		}
		// Behind it.
		t = leave + 1e-7;
	}
	if (!found)
		return;

	float distance = length(there - position);
	vec2 uv = place / u_View.ViewportSize.xy;
	vec2 border = smoothstep(vec2(0.0), vec2(0.1), min(uv, 1.0 - uv));
	float trust = border.x * border.y;
	trust *= smoothstep(0.0, 0.1, facing);
	// The deeper behind what the picture shows, the less likely it is that thick.
	trust *= 1.0 - smoothstep(0.3, 1.0, behind / SSR_THICKNESS);
	trust *= 1.0 - smoothstep(0.8, 1.0, distance / SSR_MAX_DISTANCE);
	trust *= 1.0 - smoothstep(0.7, 1.0, roughness / SSR_MAX_ROUGHNESS);
	float blur = distance * lobe * PixelsPerMeter(-there.z);
	o_Light = vec4(SampleBlurred(place, clamp(log2(max(blur, 1.0)), 0.0, float(top))) * trust, trust);
	// The mirrored thing appears that much farther away.
	o_Radius = distance * lobe * PixelsPerMeter(-position.z + (IsOrthographic() ? 0.0 : distance));
}
