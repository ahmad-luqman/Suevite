// Pictures projected onto surfaces before they are lit (Decal components). Renderer/Decals.cpp has the same formulas.
// Needs LightClusters.glsl and Material.glsl.
#ifndef SUEVITE_DECALS_GLSL
#define SUEVITE_DECALS_GLSL

// One layer per picture. Colors are multiplied by their alpha.
layout(set = 0, binding = 19) uniform texture2DArray u_DecalColors; // albedo, emissive
layout(set = 0, binding = 20) uniform texture2DArray u_DecalData;   // normal, metallic-roughness
layout(set = 0, binding = 21) uniform sampler u_DecalSampler;

void ApplyDecal(DecalData decal, inout Surface surface, vec3 position, vec3 geometricNormal, vec3 dx, vec3 dy)
{
	vec3 offset = position - decal.Center.xyz;
	vec3 local = vec3(dot(offset, decal.Axes[0].xyz) * decal.Axes[0].w, dot(offset, decal.Axes[1].xyz) * decal.Axes[1].w, dot(offset, decal.Axes[2].xyz) * decal.Axes[2].w);
	if (any(greaterThan(abs(local), vec3(1.0))))
		return;
	float facing = dot(geometricNormal, decal.Axes[2].xyz) * sqrt(decal.Axes[2].w);
	float share = decal.Color.a * clamp((facing - decal.Angle.x) * decal.Angle.y, 0.0, 1.0);
	if (share <= 0.0)
		return;

	vec2 uv = local.xy * vec2(0.5, -0.5) + 0.5;
	vec2 uvX = vec2(dot(dx, decal.Axes[0].xyz) * decal.Axes[0].w, -dot(dx, decal.Axes[1].xyz) * decal.Axes[1].w) * 0.5;
	vec2 uvY = vec2(dot(dy, decal.Axes[0].xyz) * decal.Axes[0].w, -dot(dy, decal.Axes[1].xyz) * decal.Axes[1].w) * 0.5;

	vec4 albedo = vec4(1.0);
	if (decal.Layers.x >= 0.0)
		albedo = textureGrad(sampler2DArray(u_DecalColors, u_DecalSampler), vec3(uv, decal.Layers.x), uvX, uvY);
	float coverage = albedo.a * share;
	float albedoStrength = decal.Emissive.w;
	surface.Albedo = surface.Albedo * (1.0 - coverage * albedoStrength) + albedo.rgb * decal.Color.rgb * (share * albedoStrength);

	vec2 metallicRoughness = decal.Surface.xy;
	if (decal.Layers.z >= 0.0)
		metallicRoughness *= textureGrad(sampler2DArray(u_DecalData, u_DecalSampler), vec3(uv, decal.Layers.z), uvX, uvY).bg;
	surface.Metallic = mix(surface.Metallic, metallicRoughness.x, coverage * decal.Surface.z);
	surface.Roughness = mix(surface.Roughness, clamp(metallicRoughness.y, 0.045, 1.0), coverage * decal.Surface.z);

	if (decal.Layers.y >= 0.0)
	{
		vec3 sampled = textureGrad(sampler2DArray(u_DecalData, u_DecalSampler), vec3(uv, decal.Layers.y), uvX, uvY).xyz * 2.0 - 1.0;
		vec3 N = surface.Normal;
		vec3 T = decal.Axes[0].xyz * sqrt(decal.Axes[0].w);
		T -= N * dot(N, T);
		if (dot(T, T) > 1e-8)
		{
			T = normalize(T);
			vec3 blended = mix(N, mat3(T, cross(N, T), N) * sampled, coverage * decal.Surface.w);
			if (dot(blended, blended) > 1e-12)
				surface.Normal = normalize(blended);
		}
	}

	vec3 emissive = decal.Emissive.rgb;
	if (decal.Layers.w >= 0.0)
		emissive *= textureGrad(sampler2DArray(u_DecalColors, u_DecalSampler), vec3(uv, decal.Layers.w), uvX, uvY).rgb;
	surface.Emissive += emissive * coverage;
}

// `cluster` is the fragment's cell (ClusterIndex), unused without clustered lookup. Later decals cover earlier ones.
void ApplyDecals(inout Surface surface, vec3 position, vec3 geometricNormal, uint cluster)
{
	uint count = u_View.IrradianceInfo.z;
	// Outside the loop: derivatives need every fragment of a quad to get here.
	vec3 dx = dFdx(position), dy = dFdy(position);
	uint words = DecalMaskOffset(cluster, u_View.ClusterGrid.xyz);
	for (uint word = 0u; word * 32u < count; word++)
	{
		uint left = count - word * 32u;
		uint mask = u_View.ClusterGrid.w != 0u ? u_Lights.ClusterWords[words + word] : (left >= 32u ? 0xFFFFFFFFu : (1u << left) - 1u);
		while (mask != 0u)
		{
			uint bit = uint(findLSB(mask));
			mask &= mask - 1u;
			ApplyDecal(u_Lights.Decals[word * 32u + bit], surface, position, geometricNormal, dx, dy);
		}
	}
}

#endif
