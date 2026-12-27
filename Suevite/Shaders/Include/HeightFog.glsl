// The fog medium and what lights it, shared by the passes that draw it and those that fill its volume. Mirrored by
// Renderer/Fog.cpp (keep in sync).
#ifndef SUEVITE_HEIGHT_FOG_GLSL
#define SUEVITE_HEIGHT_FOG_GLSL

// FogMode in Renderer/Fog.h.
#define FOG_NONE 0.0
#define FOG_HEIGHT 1.0
#define FOG_VOLUMETRIC 2.0

// How much denser the volume's slices are near the camera.
#define FOG_SLICE_CURVE 3.0

// (1 - exp(-x)) / x, which the plain formula loses to rounding near 0.
float AverageTransmittance(float x)
{
	return x < 1e-2 ? 1.0 - x * (0.5 - x / 6.0) : (1.0 - exp(-x)) / x;
}

float FogOpacity(float opticalDepth)
{
	return opticalDepth * AverageTransmittance(opticalDepth);
}

// The integral of the density along a ray between two distances: constant up to the fog's height, falling off above.
float FogOpticalDepth(vec3 origin, vec3 direction, float from, float to)
{
	from = max(from, u_View.FogMedium.w);
	if (to <= from)
		return 0.0;
	float falloff = u_View.FogMedium.z;
	float a = origin.y + direction.y * from - u_View.FogMedium.y;
	float b = origin.y + direction.y * to - u_View.FogMedium.y;
	float low = min(a, b), high = max(a, b);
	float rise = high - low;
	float average = exp(-falloff * max(0.5 * (low + high), 0.0));
	if (rise > 1e-5)
	{
		float below = min(high, 0.0) - min(low, 0.0);
		float above = max(high, 0.0) - max(low, 0.0);
		average = (below + above * exp(-falloff * max(low, 0.0)) * AverageTransmittance(falloff * above)) / rise;
	}
	return u_View.FogMedium.x * average * (to - from);
}

// Henyey-Greenstein, by the cosine between where the light travels and where it is seen going.
float FogPhase(float cosine)
{
	float g = u_View.FogSun.w;
	float base = 1.0 + g * g - 2.0 * g * cosine;
	return (1.0 - g * g) / (4.0 * PI * base * sqrt(base));
}

// What fog looks like in a view direction where nothing shades it: opaque fog has this color.
vec3 FogUnshadowedLight(vec3 direction, float sunVisibility)
{
	return u_View.FogColor.rgb + u_View.FogSun.rgb * (FogPhase(-dot(normalize(u_View.Sun.Direction.xyz), direction)) * sunVisibility);
}

float FogSliceDistance(float coordinate)
{
	return u_View.FogVolume.y * (exp(FOG_SLICE_CURVE * coordinate) - 1.0) / (exp(FOG_SLICE_CURVE) - 1.0);
}

float FogSliceCoordinate(float distance)
{
	return log(1.0 + distance / u_View.FogVolume.y * (exp(FOG_SLICE_CURVE) - 1.0)) / FOG_SLICE_CURVE;
}

bool FogIsOrthographic()
{
	return u_View.ClusterDepths.z > 0.5;
}

// The view-space point at a view depth under a place in the picture ((0, 0) top left).
vec3 FogViewPoint(vec2 uv, float viewDepth)
{
	vec4 far = u_View.InverseProjection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, 1.0);
	vec3 point = far.xyz / far.w;
	return FogIsOrthographic() ? vec3(point.xy, -viewDepth) : point * (viewDepth / -point.z);
}

struct FogRay
{
	vec3 Start;
	vec3 Direction;  // unit
	float Length;    // from Start to the point
};

// The ray fog lies along in front of a point: from the camera, or for an orthographic one from its near plane.
FogRay MakeFogRay(vec3 worldPosition, float viewDepth)
{
	if (FogIsOrthographic())
	{
		vec3 forward = -normalize(u_View.InverseView[2].xyz);
		float distance = viewDepth - u_View.FogVolume.x;
		return FogRay(worldPosition - forward * distance, forward, distance);
	}
	vec3 offset = worldPosition - u_View.CameraPosition.xyz;
	float distance = length(offset);
	return FogRay(u_View.CameraPosition.xyz, offset / max(distance, 1e-5), distance);
}

#endif
