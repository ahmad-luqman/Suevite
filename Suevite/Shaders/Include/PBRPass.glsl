// Clustered forward PBR. SUEVITE_REFLECTIONS also writes what of the color is reflection, which screen-space reflections replace.
#include "Common.glsl"
#include "Material.glsl"
#ifdef SUEVITE_SURFACE_SHADER
#include "Surface.glsl"
#endif
#include "PBR.glsl"
#include "Shadows.glsl"
#include "LightClusters.glsl"

layout(set = 0, binding = 5) uniform textureCube u_IrradianceMap;
layout(set = 0, binding = 6) uniform textureCube u_PrefilteredMap;
layout(set = 0, binding = 7) uniform texture2D u_BRDFLut;
layout(set = 0, binding = 8) uniform texture2D u_SSAO;
layout(set = 0, binding = 9) uniform sampler u_LinearSampler;
#include "FogApply.glsl"
#include "IrradianceVolumes.glsl"
#include "ReflectionProbes.glsl"
#include "Decals.glsl"

layout(location = 0) in vec3 v_WorldPosition;
layout(location = 1) in vec3 v_Normal;
layout(location = 2) in vec4 v_Tangent;
layout(location = 3) in vec2 v_TexCoord;
layout(location = 4) flat in uvec2 v_InstanceIndices;

layout(location = 0) out vec4 o_Color;
#ifdef SUEVITE_REFLECTIONS
layout(location = 1) out vec4 o_Reflection; // rgb: the part of o_Color that is reflected surroundings, a: roughness
layout(location = 2) out vec4 o_Specular;   // rgb: square root of the share of the light from there that becomes o_Reflection
#endif

layout(location = 5) in vec2 v_TexCoord1;

#ifdef SUEVITE_LIGHTING_CUSTOM
SurfaceInput SurfaceInputOfLight(vec3 V)
{
	vec3 normal = gl_FrontFacing ? normalize(v_Normal) : -normalize(v_Normal);
	return SurfaceInput(v_WorldPosition, normal, v_Tangent, v_TexCoord, v_TexCoord1, V, gl_FragCoord.xy / u_View.ViewportSize.xy, gl_FrontFacing, u_View.Quality.y);
}
#endif

// Transmission removes the transmitted share of the diffuse base; main() lets the destination through for it.
vec3 EvaluateSurfaceLight(Surface surface, vec3 V, vec3 L, vec3 radiance, vec3 F0)
{
#ifdef SUEVITE_LIGHTING_CUSTOM
	return LightMain(SurfaceInputOfLight(V), surface, LightInput(L, radiance));
#else
	vec3 base = EvaluateLight(surface.Normal, V, L, radiance, surface.Albedo * (1.0 - surface.Transmission), surface.Metallic, surface.Roughness, F0);
	if (surface.Clearcoat <= 0.0) return base;
	float coatF = FresnelSchlick(max(dot(surface.ClearcoatNormal, V), 0.0), vec3(0.04)).r;
	vec3 coat = EvaluateLight(surface.ClearcoatNormal, V, L, radiance, vec3(0), 0.0, surface.ClearcoatRoughness, vec3(0.04));
	return base * (1.0 - surface.Clearcoat * coatF) + surface.Clearcoat * coat;
#endif
}

void main()
{
	MaterialData material = u_Materials.Materials[v_InstanceIndices.x];
#ifdef SUEVITE_SURFACE_SHADER
	Surface surface = EvaluateCustomSurface(material, v_InstanceIndices.x, v_Normal, v_Tangent, v_TexCoord, v_TexCoord1, v_WorldPosition, gl_FrontFacing);
#else
	Surface surface = EvaluateSurface(material, v_Normal, v_Tangent, v_TexCoord, v_TexCoord1, v_WorldPosition, gl_FrontFacing);
#endif
	if (material.Params.z > 0.0 && surface.Alpha < material.Params.z)
		discard;

#ifdef SUEVITE_REFLECTIONS
	// Until the surface is known to reflect.
	o_Reflection = vec4(0.0);
	o_Specular = vec4(0.0);
#endif

	// A light capture seeing the back of a single-sided surface is inside something: no light, and alpha says so.
	if (material.NormalParams.w > 0.5 && !gl_FrontFacing)
	{
		o_Color = vec4(0.0);
		return;
	}

	float viewDepth = -(u_View.View * vec4(v_WorldPosition, 1.0)).z;
	bool clustered = u_View.ClusterGrid.w != 0u;
	uint cluster = 0u;
	if (clustered)
	{
		// Use the active render area, not the backing allocation or output dimensions.
		uvec2 tile = min(uvec2(gl_FragCoord.xy / u_View.ViewportSize.xy * vec2(u_View.ClusterGrid.xy)), u_View.ClusterGrid.xy - 1u);
		cluster = ClusterIndex(uvec3(tile, ClusterSlice(u_View.ClusterDepths, viewDepth, u_View.ClusterGrid.z)), u_View.ClusterGrid.xyz);
	}
	if (u_View.IrradianceInfo.z > 0u && material.Emissive.w > 0.5)
		ApplyDecals(surface, v_WorldPosition, gl_FrontFacing ? normalize(v_Normal) : -normalize(v_Normal), cluster);

#ifdef SUEVITE_LIGHTING_UNLIT
	float unlitCoverage = material.Extensions.w > 0.5 ? surface.Alpha : 1.0;
	o_Color = ApplyFog(vec4((surface.Albedo + surface.Emissive) * unlitCoverage, unlitCoverage * (1.0 - surface.Transmission)), v_WorldPosition, gl_FragCoord.xy);
	return;
#endif

	vec3 N = surface.Normal;
	vec3 geometricNormal = normalize(v_Normal);
	vec3 V = normalize(u_View.CameraPosition.xyz - v_WorldPosition);
	vec3 F0 = mix(vec3(0.04), surface.Albedo, surface.Metallic);
	vec3 color = vec3(0.0);

	// Directional light with cascaded soft shadows.
	if (u_View.Sun.Direction.w > 0.5)
	{
		float shadow = ComputeShadow(v_WorldPosition, geometricNormal, viewDepth, gl_FragCoord.xy);
		vec3 L = -normalize(u_View.Sun.Direction.xyz);
		color += EvaluateSurfaceLight(surface, V, L, u_View.Sun.Color.rgb * shadow, F0);
	}

	// Additional directional lights (unshadowed), then point and spot lights.
	uint lightCount = uint(u_View.EnvironmentParams.w);
	uint clusterOffset = 0u;
	if (clustered)
	{
		clusterOffset = ClusterListOffset(cluster);
		lightCount = u_Lights.ClusterWords[clusterOffset];
	}
	uint visitedLights = 0u;
	for (uint i = 0u; i < lightCount; i++)
	{
		visitedLights++;
		uint lightIndex = clustered ? u_Lights.ClusterWords[clusterOffset + 1u + i] : i;
		LightData light = u_Lights.Lights[lightIndex];
		if (light.Color.w == LIGHT_TYPE_DIRECTIONAL)
		{
			color += EvaluateSurfaceLight(surface, V, -normalize(light.Direction.xyz), light.Color.rgb, F0);
			continue;
		}
		vec3 toLight = light.Position.xyz - v_WorldPosition;
		float distance = length(toLight);
		if (distance > light.Position.w)
			continue;
		vec3 L = toLight / max(distance, 1e-4);
		float attenuation = RangeAttenuation(distance, light.Position.w);
		if (light.Color.w == LIGHT_TYPE_SPOT)
		{
			float cosAngle = dot(-L, normalize(light.Direction.xyz));
			attenuation *= smoothstep(light.Direction.w, light.Params.x, cosAngle);
		}
		if (attenuation > 0.0)
			attenuation *= ComputeLocalShadow(light, v_WorldPosition, geometricNormal);
		color += EvaluateSurfaceLight(surface, V, L, light.Color.rgb * attenuation, F0);
	}

	if (u_View.ClusterDepths.w > 0.5)
	{
		o_Color = vec4(vec3(float(visitedLights) / float(MAX_LIGHTS)), 1.0);
		return;
	}

	// Image-based ambient lighting (diffuse irradiance + split-sum specular), occluded by SSAO. Baked light takes the place
	// of the sky's and of the constant ambient color where there is some.
	float NdotV = max(dot(N, V), 1e-4);
	vec3 F = FresnelSchlickRoughness(NdotV, F0, surface.Roughness);
	vec3 kD = (1.0 - F) * (1.0 - surface.Metallic);
	float rotation = u_View.EnvironmentParams.x;
	vec3 irradiance = texture(samplerCube(u_IrradianceMap, u_LinearSampler), RotateY(N, -rotation)).rgb;
	vec3 R = reflect(-V, N);
	float maxMip = u_View.EnvironmentParams.y - 1.0;
	vec3 prefiltered = textureLod(samplerCube(u_PrefilteredMap, u_LinearSampler), RotateY(R, -rotation), surface.Roughness * maxMip).rgb;
	vec2 brdf = texture(sampler2D(u_BRDFLut, u_LinearSampler), vec2(NdotV, surface.Roughness)).rg;
	vec3 skyIrradiance = irradiance * u_View.AmbientColor.w;
	vec4 baked = SampleIrradiance(v_WorldPosition, gl_FrontFacing ? geometricNormal : -geometricNormal, N);
	vec3 diffuse = kD * (skyIrradiance * (1.0 - baked.a) + baked.rgb) + u_View.AmbientColor.rgb * (1.0 - baked.a);
	vec4 probes = SampleReflection(v_WorldPosition, R, surface.Roughness);
	vec3 reflection = OccludeReflection(prefiltered * u_View.AmbientColor.w, surface.Roughness, skyIrradiance, baked) * (1.0 - probes.a) + probes.rgb;
	vec3 specular = F * brdf.x + brdf.y;
	vec3 ambient = diffuse * surface.Albedo * (1.0 - surface.Transmission) + reflection * specular;
	if (surface.Clearcoat > 0.0)
	{
		float coatNV = max(dot(surface.ClearcoatNormal, V), 1e-4);
		float coatF = FresnelSchlick(coatNV, vec3(0.04)).r;
		vec3 coatR = reflect(-V, surface.ClearcoatNormal);
		vec3 coatEnv = textureLod(samplerCube(u_PrefilteredMap, u_LinearSampler), RotateY(coatR, -rotation), surface.ClearcoatRoughness * maxMip).rgb;
		vec4 coatProbes = SampleReflection(v_WorldPosition, coatR, surface.ClearcoatRoughness);
		vec3 coatReflection = OccludeReflection(coatEnv * u_View.AmbientColor.w, surface.ClearcoatRoughness, skyIrradiance, baked) * (1.0 - coatProbes.a) + coatProbes.rgb;
		vec2 coatBRDF = texture(sampler2D(u_BRDFLut, u_LinearSampler), vec2(coatNV, surface.ClearcoatRoughness)).rg;
		specular *= 1.0 - surface.Clearcoat * coatF;
		ambient = ambient * (1.0 - surface.Clearcoat * coatF) + surface.Clearcoat * coatReflection * (0.04 * coatBRDF.x + coatBRDF.y);
	}

	float occlusion = surface.Occlusion;
	if (u_View.EnvironmentParams.z > 0.5)
		occlusion *= texture(sampler2D(u_SSAO, u_LinearSampler), gl_FragCoord.xy * u_View.ViewportSize.zw).r;
	color += ambient * occlusion;
	color += surface.Emissive;

	// Premultiplied output (blend One, InvSrcAlpha): coverage scales the color, and thin transmission lowers only
	// the destination's occlusion, so reflected specular stays visible even at full transmission. Refraction,
	// volume absorption and background blur are not modeled.
	float coverage = material.Extensions.w > 0.5 ? surface.Alpha : 1.0;
	o_Color = ApplyFog(vec4(color * coverage, coverage * (1.0 - surface.Transmission)), v_WorldPosition, gl_FragCoord.xy);
#ifdef SUEVITE_REFLECTIONS
	specular = clamp(specular * occlusion, 0.0, 1.0);
	if (HasFog())
		specular *= 1.0 - EvaluateFog(v_WorldPosition, gl_FragCoord.xy).a;
	o_Reflection = vec4(reflection * specular, surface.Roughness);
	o_Specular = vec4(sqrt(specular), 0.0);
#endif
}
