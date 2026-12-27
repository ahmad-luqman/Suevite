// Baked indirect light from the scene's IrradianceVolumes. Renderer/IrradianceVolumes.cpp has the same formulas. Needs
// u_LinearSampler (set 0, binding 9) declared before it.
#ifndef SUEVITE_IRRADIANCE_VOLUMES_GLSL
#define SUEVITE_IRRADIANCE_VOLUMES_GLSL

// One tile per probe, each an octahedral map with a border of one texel.
layout(set = 0, binding = 16) uniform texture2D u_ProbeIrradiance; // rgb: irradiance / PI, a: 0 for a probe inside geometry
layout(set = 0, binding = 17) uniform texture2D u_ProbeDistance;   // mean distance to surfaces and mean of its square

#define PROBE_TILES_PER_ROW 64u
#define PROBE_IRRADIANCE_TEXELS 6.0
#define PROBE_DISTANCE_TEXELS 14.0

vec2 OctahedralEncode(vec3 direction)
{
	vec2 point = direction.xy / (abs(direction.x) + abs(direction.y) + abs(direction.z));
	return direction.z >= 0.0 ? point : (1.0 - abs(point.yx)) * vec2(point.x >= 0.0 ? 1.0 : -1.0, point.y >= 0.0 ? 1.0 : -1.0);
}

vec4 SampleProbeMap(texture2D atlas, uint tile, vec2 octahedral, float texels)
{
	vec2 corner = vec2(tile % PROBE_TILES_PER_ROW, tile / PROBE_TILES_PER_ROW) * (texels + 2.0) + 1.0;
	vec2 place = corner + (octahedral * 0.5 + 0.5) * texels;
	return textureLod(sampler2D(atlas, u_LinearSampler), place / vec2(textureSize(sampler2D(atlas, u_LinearSampler), 0)), 0.0);
}

vec3 SampleIrradianceVolume(IrradianceVolumeData volume, vec3 position, vec3 surfaceNormal, vec3 normal)
{
	vec3 spacing = volume.Spacing.xyz;
	vec3 last = vec3(volume.Counts.xyz - 1u);
	vec3 offsetPosition = position + surfaceNormal * volume.Params.z;
	vec3 grid = clamp(offsetPosition / spacing - 0.5, vec3(0.0), last);
	vec3 base = floor(grid);
	vec3 share = grid - base;
	vec2 irradiancePlace = OctahedralEncode(normal);
	vec3 sum = vec3(0.0);
	float weights = 0.0;
	for (uint i = 0u; i < 8u; i++)
	{
		vec3 corner = vec3(i & 1u, (i >> 1u) & 1u, i >> 2u);
		vec3 probe = min(base + corner, last);
		vec3 place = (probe + 0.5) * spacing;
		uvec3 index = uvec3(probe);
		uint tile = volume.Counts.w + index.x + (index.y + index.z * volume.Counts.y) * volume.Counts.x;
		vec3 trilinear = mix(1.0 - share, share, corner);

		// Probes behind the surface count less, but not nothing: their neighbors may be hidden.
		vec3 toProbe = place - position;
		float facing = dot(toProbe, normal) / max(length(toProbe), 1e-4) * 0.5 + 0.5;
		float weight = facing * facing + 0.2;

		vec3 fromProbe = offsetPosition - place;
		float distance = length(fromProbe);
		if (distance > 1e-4)
		{
			// Chebyshev's bound on how much of what the probe sees that way is at least as far.
			vec2 moments = SampleProbeMap(u_ProbeDistance, tile, OctahedralEncode(fromProbe / distance), PROBE_DISTANCE_TEXELS).rg;
			float beyond = distance / volume.Params.y - moments.x;
			if (beyond > 0.0)
			{
				float variance = abs(moments.y - moments.x * moments.x);
				float visible = variance / max(variance + beyond * beyond, 1e-10);
				weight *= max(visible * visible * visible, 0.05);
			}
		}
		// Little light comes from what is mostly hidden, without a visible edge where it goes.
		if (weight < 0.2)
			weight *= weight * weight / 0.04;
		vec4 light = SampleProbeMap(u_ProbeIrradiance, tile, irradiancePlace, PROBE_IRRADIANCE_TEXELS);
		// What was filled in for a probe inside geometry counts only where nothing else does.
		weight *= trilinear.x * trilinear.y * trilinear.z * max(light.a, 1e-6);
		sum += weight * light.rgb;
		weights += weight;
	}
	return sum / max(weights, 1e-20);
}

// rgb: irradiance / PI from the volumes, a: how much of the light there they decide; the sky's and AmbientColor's get the rest.
vec4 SampleIrradiance(vec3 worldPosition, vec3 surfaceNormal, vec3 normal)
{
	vec4 light = vec4(0.0);
	for (uint i = 0u; i < u_View.IrradianceInfo.x; i++)
	{
		IrradianceVolumeData volume = u_View.IrradianceVolumes[i];
		mat3 toVolume = transpose(mat3(volume.Rows[0].xyz, volume.Rows[1].xyz, volume.Rows[2].xyz));
		vec3 position = toVolume * worldPosition + vec3(volume.Rows[0].w, volume.Rows[1].w, volume.Rows[2].w);
		vec3 size = volume.Spacing.xyz * vec3(volume.Counts.xyz);
		float outside = length(max(max(-position, position - size), vec3(0.0)));
		float share = (1.0 - light.a) * clamp(1.0 - (outside - 1e-3) / max(volume.Params.x, 1e-3), 0.0, 1.0);
		if (share <= 0.0)
			continue;
		light += vec4(SampleIrradianceVolume(volume, position, toVolume * surfaceNormal, toVolume * normal) * volume.Spacing.w, 1.0) * share;
	}
	return light;
}

// The sky's reflection knows no walls either. Where the light is baked, what is rough reflects that light, and what is smooth
// the sky as dim as it is there.
vec3 OccludeReflection(vec3 reflection, float roughness, vec3 skyIrradiance, vec4 baked)
{
	if (baked.a <= 0.0)
		return reflection;
	const vec3 luminance = vec3(0.2126, 0.7152, 0.0722);
	vec3 inside = baked.rgb / baked.a;
	float dimmed = clamp(dot(inside, luminance) / max(dot(skyIrradiance, luminance), 1e-4), 0.0, 1.0);
	return mix(reflection, mix(reflection * dimmed, inside, roughness), baked.a);
}

#endif
