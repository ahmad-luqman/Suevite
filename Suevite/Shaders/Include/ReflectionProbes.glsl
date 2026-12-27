// What surfaces reflect of the pictures of the scene's ReflectionProbes. Renderer/ReflectionProbes.cpp has the same formulas.
// Needs u_LinearSampler (set 0, binding 9) declared before it.
#ifndef SUEVITE_REFLECTION_PROBES_GLSL
#define SUEVITE_REFLECTION_PROBES_GLSL

// One cube per picture, prefiltered like the sky's.
layout(set = 0, binding = 18) uniform textureCubeArray u_ReflectionProbes;

#define REFLECTION_MAX_LEVEL 5.0

// rgb: light from the probes, a: how much of the reflection they decide; the sky's gets the rest.
vec4 SampleReflection(vec3 worldPosition, vec3 direction, float roughness)
{
	vec4 light = vec4(0.0);
	for (uint i = 0u; i < u_View.IrradianceInfo.y; i++)
	{
		ReflectionProbeData probe = u_View.ReflectionProbes[i];
		mat3 toProbe = transpose(mat3(probe.Rows[0].xyz, probe.Rows[1].xyz, probe.Rows[2].xyz));
		vec3 position = toProbe * worldPosition + vec3(probe.Rows[0].w, probe.Rows[1].w, probe.Rows[2].w);
		vec3 halfSize = probe.HalfSize.xyz;
		float outside = length(max(abs(position) - halfSize, vec3(0.0)));
		float share = (1.0 - light.a) * clamp(1.0 - (outside - 1e-3) / max(probe.Params.x, 1e-3), 0.0, 1.0);
		if (share <= 0.0)
			continue;
		// The picture is on the sides of the box: look where the ray meets them, not along the ray.
		vec3 from = clamp(position, -halfSize, halfSize);
		vec3 ray = toProbe * direction;
		vec3 towards = mix(from, -from, lessThan(ray, vec3(0.0)));
		vec3 distances = (halfSize - towards) / max(abs(ray), vec3(1e-6));
		float distance = min(distances.x, min(distances.y, distances.z));
		vec3 lookup = from + ray * distance - probe.Capture.xyz;
		float seen = length(lookup);
		if (seen < 1e-4)
			lookup = ray;
		// A wall that is closer to the surface than to the picture's place blurs less.
		float closer = clamp(distance / max(seen, 1e-4), 0.0, 1.0);
		float level = roughness * mix(closer, 1.0, roughness) * REFLECTION_MAX_LEVEL;
		vec3 picture = textureLod(samplerCubeArray(u_ReflectionProbes, u_LinearSampler), vec4(lookup, probe.Capture.w), level).rgb;
		light += vec4(picture * probe.HalfSize.w, 1.0) * share;
	}
	return light;
}

#endif
