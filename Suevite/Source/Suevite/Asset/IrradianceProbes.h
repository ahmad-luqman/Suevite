#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	// The baked light of an IrradianceVolume (.bprobes, written by lighting.bake): a grid of points that each know the light
	// arriving from every direction and how far the nearest surfaces are. Immutable once published; AssetManager loads and
	// caches it. Everything is in the volume's own space, so the light turns and moves with the entity.
	struct IrradianceProbes
	{
		static constexpr std::string_view Extension = ".bprobes";
		// Side of a probe's octahedral maps, without the border that filtering needs (Renderer/IrradianceVolumes adds it).
		static constexpr uint32_t IrradianceTexels = 6;
		static constexpr uint32_t DistanceTexels = 14;
		static constexpr uint32_t IrradianceValues = IrradianceTexels * IrradianceTexels * 3;
		static constexpr uint32_t DistanceValues = DistanceTexels * DistanceTexels * 2;
		static constexpr uint32_t MinPerAxis = 1;
		static constexpr uint32_t MaxPerAxis = 128;
		static constexpr uint32_t MaxProbes = 8192;
		static constexpr float MaxSize = 10000.0f;

		// Probes along each axis, x fastest, then y. Each is in the middle of its cell of the box, so none lies on the walls of
		// a room that the box fills.
		glm::uvec3 Counts = glm::uvec3(MinPerAxis);
		// The box in meters.
		glm::vec3 Size = glm::vec3(1.0f);
		// Per probe: 1, or 0 for one inside geometry, whose light is its neighbors' and counts only where no other probe does.
		std::vector<uint8_t> Valid;
		// Per probe and texel: irradiance over pi (what a white surface reflects) as RGB half floats.
		std::vector<uint16_t> Irradiance;
		// Per probe and texel: the mean distance to surfaces and the mean of its square, 65535 being GetDistanceLimit and 1.
		std::vector<uint16_t> Distance;

		// Sizes the arrays for Counts: no light, and nothing in the way.
		void Allocate();
		uint32_t GetProbeCount() const { return Counts.x * Counts.y * Counts.z; }
		glm::vec3 GetSpacing() const { return Size / glm::vec3(Counts); }
		// Distances past this are all the same to a probe: no point it lights is as far.
		float GetDistanceLimit() const { return GetDistanceLimit(GetSpacing()); }
		static float GetDistanceLimit(const glm::vec3& spacing) { return glm::length(spacing) * 1.5f; }
		uint32_t GetInvalidCount() const;
		// Meters from the box's lowest corner.
		glm::vec3 GetPosition(uint32_t probe) const { return (glm::vec3(probe % Counts.x, probe / Counts.x % Counts.y, probe / (Counts.x * Counts.y)) + 0.5f) * GetSpacing(); }

		static bool IsProbesFile(const std::string& path);
		// Whether a grid can be stored: the problem, or empty.
		static std::string ValidateGrid(const glm::uvec3& counts, const glm::vec3& size);
		// Strict: exact length, known version, finite light that is not negative.
		static std::optional<IrradianceProbes> Parse(std::span<const uint8_t> data, std::string& outError);
		std::vector<uint8_t> Serialize() const;
	};

	// Octahedral maps: the sphere unfolded onto a square. Mirrors Include/IrradianceVolumes.glsl.
	namespace Octahedral {

		// A unit direction to [-1, 1] on both axes, and back.
		glm::vec2 Encode(const glm::vec3& direction);
		glm::vec3 Decode(const glm::vec2& point);
		// The direction a texel's center stands for.
		glm::vec3 TexelDirection(uint32_t x, uint32_t y, uint32_t size);
		// The texel to show at a place up to one texel outside the map, so that filtering continues across its edges.
		glm::uvec2 WrapTexel(int x, int y, uint32_t size);

	}

}
