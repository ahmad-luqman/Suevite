#pragma once

#include "Suevite/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace Suevite {

	class Scene;
	struct FogComponent;

	// Shared validation for authored components and defensive renderer consumption: the problem, or empty.
	std::string ValidateFog(const FogComponent& fog);
	// The enabled component with the highest Priority (lowest UUID on ties), as for post-processing. nullopt: no fog.
	std::optional<FogComponent> ResolveFog(const Scene& scene, UUID* selected = nullptr);

	// The fog block of ViewConstants (Include/Common.glsl).
	struct GpuFogConstants
	{
		glm::vec4 Color;  // rgb: light the fog scatters from everywhere, w: FogMode
		glm::vec4 Medium; // density, height, height falloff, start distance
		glm::vec4 Sun;    // rgb: the sun's radiance times LightScattering, w: anisotropy
		glm::vec4 Limits; // maximum opacity, share on the background, LightScattering, background shown (0 or 1)
		glm::vec4 Volume; // view depth where fog begins, and how far from there the volume reaches
	};
	static_assert(sizeof(GpuFogConstants) == 80);

	enum class FogMode : uint32_t
	{
		None = 0,
		Height = 1,
		Volumetric = 2
	};

	// Headless mirrors of Include/HeightFog.glsl, used as test oracles. Density is constant up to Height and falls off
	// exponentially above it, so its integral along a ray is exact and no ray ever overflows below the ground.

	// The integral of the density between two distances along a ray (unit direction).
	float FogOpticalDepth(const FogComponent& fog, const glm::vec3& origin, const glm::vec3& direction, float from, float to);
	// 1 - exp(-opticalDepth), exact for thin fog too.
	float FogOpacity(float opticalDepth);
	// Henyey-Greenstein: the share of light scattered per steradian, by the cosine between where it travels and where it
	// is seen going.
	float FogPhase(float cosine, float anisotropy);
	// Boundary of the volume's slices: 0..1 across them to distance from their start, denser near the camera; and back.
	float FogSliceDistance(float coordinate, float range);
	float FogSliceCoordinate(float distance, float range);

}
