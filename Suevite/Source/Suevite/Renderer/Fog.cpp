#include "Suevite/Renderer/Fog.h"

#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Scene.h"

#include <glm/gtc/constants.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace Suevite {

	namespace {

		// Matches FOG_SLICE_CURVE in HeightFog.glsl.
		constexpr float SliceCurve = 3.0f;

		// (1 - exp(-x)) / x, which the plain formula loses to rounding near 0.
		float AverageTransmittance(float x)
		{
			return x < 1e-2f ? 1.0f - x * (0.5f - x / 6.0f) : (1.0f - std::exp(-x)) / x;
		}

	}

	std::string ValidateFog(const FogComponent& fog)
	{
		struct Range
		{
			const char* Name;
			float Value, Min, Max;
		};
		const Range ranges[] = {
			{ "Color", fog.Color.x, 0.0f, FogComponent::MaxRadiance },
			{ "Color", fog.Color.y, 0.0f, FogComponent::MaxRadiance },
			{ "Color", fog.Color.z, 0.0f, FogComponent::MaxRadiance },
			{ "Density", fog.Density, 0.0f, FogComponent::MaxDensity },
			{ "Height", fog.Height, -FogComponent::MaxDistance, FogComponent::MaxDistance },
			{ "HeightFalloff", fog.HeightFalloff, 0.0f, FogComponent::MaxDensity },
			{ "StartDistance", fog.StartDistance, 0.0f, FogComponent::MaxDistance },
			{ "MaxOpacity", fog.MaxOpacity, 0.0f, 1.0f },
			{ "SkyAmount", fog.SkyAmount, 0.0f, 1.0f },
			{ "LightScattering", fog.LightScattering, 0.0f, FogComponent::MaxLightScattering },
			{ "Anisotropy", fog.Anisotropy, -FogComponent::MaxAnisotropy, FogComponent::MaxAnisotropy },
			{ "VolumetricDistance", fog.VolumetricDistance, 1.0f, FogComponent::MaxVolumetricDistance },
		};
		const auto invalid = std::ranges::find_if(ranges, [](const Range& range) { return !std::isfinite(range.Value) || range.Value < range.Min || range.Value > range.Max; });
		return invalid == std::end(ranges) ? std::string() : fmt::format("{} {} must be in [{}, {}]", invalid->Name, invalid->Value, invalid->Min, invalid->Max);
	}

	std::optional<FogComponent> ResolveFog(const Scene& scene, UUID* selected)
	{
		const FogComponent* winner = nullptr;
		UUID id = 0;
		for (const auto entity : scene.GetRegistry().view<const IDComponent, const FogComponent>())
		{
			const auto& fog = scene.GetRegistry().get<FogComponent>(entity);
			const UUID candidate = scene.GetRegistry().get<IDComponent>(entity).ID;
			if (fog.Enabled && (!winner || fog.Priority > winner->Priority || (fog.Priority == winner->Priority && candidate < id)))
			{
				winner = &fog;
				id = candidate;
			}
		}
		if (selected)
			*selected = id;
		return winner ? std::optional(*winner) : std::nullopt;
	}

	float FogOpticalDepth(const FogComponent& fog, const glm::vec3& origin, const glm::vec3& direction, float from, float to)
	{
		from = std::max(from, fog.StartDistance);
		if (to <= from)
			return 0.0f;
		const float a = origin.y + direction.y * from - fog.Height;
		const float b = origin.y + direction.y * to - fog.Height;
		const float low = std::min(a, b), high = std::max(a, b);
		const float rise = high - low;
		float average = std::exp(-fog.HeightFalloff * std::max(0.5f * (low + high), 0.0f));
		if (rise > 1e-5f)
		{
			const float below = std::min(high, 0.0f) - std::min(low, 0.0f);
			const float above = std::max(high, 0.0f) - std::max(low, 0.0f);
			average = (below + above * std::exp(-fog.HeightFalloff * std::max(low, 0.0f)) * AverageTransmittance(fog.HeightFalloff * above)) / rise;
		}
		return fog.Density * average * (to - from);
	}

	float FogOpacity(float opticalDepth)
	{
		return opticalDepth * AverageTransmittance(opticalDepth);
	}

	float FogPhase(float cosine, float anisotropy)
	{
		const float squared = anisotropy * anisotropy;
		const float base = 1.0f + squared - 2.0f * anisotropy * cosine;
		return (1.0f - squared) / (4.0f * glm::pi<float>() * base * std::sqrt(base));
	}

	float FogSliceDistance(float coordinate, float range)
	{
		return range * (std::exp(SliceCurve * coordinate) - 1.0f) / (std::exp(SliceCurve) - 1.0f);
	}

	float FogSliceCoordinate(float distance, float range)
	{
		return std::log(1.0f + distance / range * (std::exp(SliceCurve) - 1.0f)) / SliceCurve;
	}

}
