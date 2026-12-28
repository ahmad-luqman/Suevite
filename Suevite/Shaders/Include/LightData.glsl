#ifndef SUEVITE_LIGHT_DATA_GLSL
#define SUEVITE_LIGHT_DATA_GLSL

// Match GpuLightType in LightClusters.h.
const float LIGHT_TYPE_POINT = 0.0;
const float LIGHT_TYPE_SPOT = 1.0;
const float LIGHT_TYPE_DIRECTIONAL = 2.0;

struct LightData
{
	vec4 Position;        // xyz, w: range (point, spot)
	vec4 Color;           // rgb * intensity, w: type (0 point, 1 spot, 2 unshadowed directional)
	vec4 Direction;       // xyz: direction the light travels (spot, directional), w: cos(outer)
	vec4 Params;          // x: cos(inner), y: first shadow map + 1 (0 = none), z: PCF radius in texels
};

// GpuDecal (Renderer/Decals.h).
#define MAX_DECALS 256
#define DECAL_MASK_WORDS 8u
struct DecalData
{
	vec4 Center;
	vec4 Axes[3];         // from the middle of the box to its sides, w: 1 / length squared
	vec4 Color;           // w: opacity
	vec4 Emissive;        // w: strength of the albedo
	vec4 Surface;         // metallic, roughness, strength of both, strength of the normal map
	vec4 Angle;           // x: cosine where it is gone, y: 1 / how much more until it is whole
	vec4 Layers;          // albedo, normal, metallic-roughness, emissive; -1: none
};

// One descriptor covers both the CPU-uploaded light and decal records and GPU-built lists. Keeping them
// together preserves the four-storage-buffer frame layout supported by Vulkan core devices.
#ifdef SUEVITE_LIGHT_BUFFER_WRITABLE
layout(std430, set = 0, binding = 3) buffer LightBuffer
#else
layout(std430, set = 0, binding = 3) readonly buffer LightBuffer
#endif
{
	LightData Lights[MAX_LIGHTS];
	DecalData Decals[MAX_DECALS];
	// Per cell a count followed by MAX_LIGHTS ordered indices; then per cell DECAL_MASK_WORDS with a bit per decal.
	uint ClusterWords[];
} u_Lights;

#endif
