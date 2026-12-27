// Compiled only at run time, into the mesh passes of a surface shader (.bshader; see Docs/CustomShaders.md and
// Asset/SurfaceShader): what the user's code sees, the code itself, and the wrapper the passes call.
#ifndef SUEVITE_SURFACE_GLSL
#define SUEVITE_SURFACE_GLSL

#include "Material.glsl"
#include "PBR.glsl"

struct SurfaceInput
{
	vec3 WorldPosition;
	vec3 WorldNormal;   // unit, interpolated, turned towards the side being drawn
	vec4 WorldTangent;  // xyz: along +U, w: handedness (the bitangent is cross(WorldNormal, xyz) * w)
	vec2 UV;
	vec2 UV1;
	vec3 ViewDirection; // unit, from the surface to the camera (also in the shadow pass)
	vec2 ScreenUV;      // (0, 0) is the picture's top-left; (0, 0) everywhere in the shadow pass
	bool FrontFacing;
	float Time;         // seconds of play; 0 while editing
};

struct LightInput
{
	vec3 Direction;     // unit, from the surface to the light
	vec3 Radiance;      // color and intensity after attenuation and shadows
};

// The world-space normal for a normal map's sample; scale strengthens or flattens its bumps.
vec3 ApplyNormalMap(SurfaceInput fragment, vec3 sampled, float scale)
{
	return MapNormal(fragment.WorldNormal, fragment.WorldTangent, sampled, fragment.UV, fragment.WorldPosition, scale, false);
}

// Generated from the shader's #pragma param lines: SurfaceParameters params, its loader, and a macro per texture.
#include "<parameters>"
#include "<surface>"

Surface EvaluateCustomSurface(MaterialData material, uint materialIndex, vec3 normal, vec4 tangent, vec2 uv, vec2 uv1, vec3 position, bool frontFacing)
{
	Surface surface = EvaluateSurface(material, normal, tangent, uv, uv1, position, frontFacing);
	SurfaceInput fragment;
	fragment.WorldPosition = position;
	fragment.WorldNormal = frontFacing ? normalize(normal) : -normalize(normal);
	fragment.WorldTangent = tangent;
	fragment.UV = uv;
	fragment.UV1 = uv1;
	fragment.ViewDirection = normalize(u_View.CameraPosition.xyz - position);
#ifdef SUEVITE_SHADOW_PASS
	fragment.ScreenUV = vec2(0.0);
#else
	fragment.ScreenUV = gl_FragCoord.xy / u_View.ViewportSize.xy;
#endif
	fragment.FrontFacing = frontFacing;
	fragment.Time = u_View.Quality.y;
	// The parameters' record follows the material's own.
	LoadParameters(u_Materials.Materials[materialIndex + 1u]);
	SurfaceMain(fragment, surface);

	// The lighting code relies on these ranges.
	surface.Normal = dot(surface.Normal, surface.Normal) > 1e-12 ? normalize(surface.Normal) : fragment.WorldNormal;
	surface.ClearcoatNormal = dot(surface.ClearcoatNormal, surface.ClearcoatNormal) > 1e-12 ? normalize(surface.ClearcoatNormal) : fragment.WorldNormal;
	surface.Metallic = clamp(surface.Metallic, 0.0, 1.0);
	surface.Roughness = clamp(surface.Roughness, 0.045, 1.0);
	surface.Occlusion = clamp(surface.Occlusion, 0.0, 1.0);
	surface.Alpha = clamp(surface.Alpha, 0.0, 1.0);
	surface.Clearcoat = clamp(surface.Clearcoat, 0.0, 1.0);
	surface.ClearcoatRoughness = clamp(surface.ClearcoatRoughness, 0.045, 1.0);
	// Only a material that is drawn in the blended pass shows what lies behind it.
	bool blended = material.Extensions.w > 0.5 || material.Extensions.z > 0.0;
	surface.Transmission = blended ? clamp(surface.Transmission, 0.0, 1.0) : 0.0;
	return surface;
}

#endif
