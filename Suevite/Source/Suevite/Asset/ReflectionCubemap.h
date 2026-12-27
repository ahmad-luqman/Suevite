#pragma once

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	// What a ReflectionProbe pictured (.breflection, written by lighting.bake): the light arriving at one point from every
	// direction, blurred more in each mip level as rougher surfaces reflect it. Immutable once published; AssetManager loads
	// and caches it. Everything is in the probe's own space, so the picture turns with the entity.
	struct ReflectionCubemap
	{
		static constexpr std::string_view Extension = ".breflection";
		// The same for every file, as they share one cube array on the GPU.
		static constexpr uint32_t Size = 256;
		// The last one is what a roughness of 1 reflects.
		static constexpr uint32_t MipCount = 6;
		static constexpr uint32_t FaceCount = 6;
		// Farther from the box's middle no component can put the picture.
		static constexpr float MaxDistance = 10000.0f;
		// A picture that sees more than this of the inside of things was taken inside one.
		static constexpr float MaxInsideShare = 0.25f;

		// Where it was pictured, in meters from the box's middle.
		glm::vec3 Position = glm::vec3(0.0f);
		// How much of what it saw is the inside of single-sided surfaces, 0 to 1.
		float InsideShare = 0.0f;
		// B10G11R11 floats: mip by mip, in each face by face (+X, -X, +Y, -Y, +Z, -Z), top row first.
		std::vector<uint32_t> Texels;

		static constexpr uint32_t GetMipSize(uint32_t mip) { return Size >> mip; }
		// The index of a face's first texel.
		static constexpr size_t GetOffset(uint32_t mip, uint32_t face)
		{
			size_t offset = 0;
			for (uint32_t i = 0; i < mip; i++)
				offset += size_t{ GetMipSize(i) } * GetMipSize(i) * FaceCount;
			return offset + size_t{ face } * GetMipSize(mip) * GetMipSize(mip);
		}
		static constexpr size_t GetTexelCount() { return GetOffset(MipCount, 0); }
		bool IsInsideGeometry() const { return InsideShare > MaxInsideShare; }

		static bool IsCubemapFile(const std::string& path);
		// Strict: exact length, known version, finite light.
		static std::optional<ReflectionCubemap> Parse(std::span<const uint8_t> data, std::string& outError);
		std::vector<uint8_t> Serialize() const;

		// Three half floats as one texel, rounded; what is negative or not a number becomes 0, and what is too bright the brightest.
		static uint32_t PackTexel(uint16_t red, uint16_t green, uint16_t blue);
		static glm::vec3 UnpackTexel(uint32_t texel);
	};

}
