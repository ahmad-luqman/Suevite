#include "Suevite/Asset/ReflectionCubemap.h"

#include "Suevite/Core/Assert.h"
#include "Suevite/Core/FileSystem.h"

#include <glm/gtc/packing.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <bit>
#include <cmath>

namespace Suevite {

	namespace {

		// Little-endian: the magic, the version, the side of the first mip level, the mip levels, Position, InsideShare, then Texels.
		constexpr std::string_view Magic = "SVREFLCT";
		constexpr uint32_t Version = 1;
		constexpr size_t HeaderSize = 8 + 3 * 4 + 3 * 4 + 4;

		// All of these floats have the exponent of a half float and fewer bits after it.
		constexpr uint32_t RedShift = 0, GreenShift = 11, BlueShift = 22;
		constexpr uint32_t Mask11 = 0x7ff, Mask10 = 0x3ff;
		constexpr uint32_t Infinity11 = 0x7c0, Infinity10 = 0x3e0;
		constexpr uint16_t HalfInfinity = 0x7c00;

		uint32_t ReadU32(const uint8_t* data)
		{
			return uint32_t{ data[0] } | uint32_t{ data[1] } << 8 | uint32_t{ data[2] } << 16 | uint32_t{ data[3] } << 24;
		}

		void WriteU32(std::vector<uint8_t>& out, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				out.push_back(static_cast<uint8_t>(value >> shift & 0xff));
		}

		bool IsFinite(uint32_t texel)
		{
			return (texel >> RedShift & Mask11) < Infinity11 && (texel >> GreenShift & Mask11) < Infinity11 && (texel >> BlueShift & Mask10) < Infinity10;
		}

		uint32_t RoundHalf(uint16_t half, uint32_t droppedBits)
		{
			// Negative numbers, and those that are none.
			if ((half & 0x8000) != 0 || half > HalfInfinity)
				return 0;
			const uint32_t largest = (uint32_t{ HalfInfinity } >> droppedBits) - 1;
			// Rounding up carries into the exponent, which is the next larger number.
			return std::min((uint32_t{ half } + (1u << (droppedBits - 1))) >> droppedBits, largest);
		}

	}

	bool ReflectionCubemap::IsCubemapFile(const std::string& path)
	{
		return FileSystem::GetLowercaseExtension(FileSystem::PathFromUtf8(path)) == Extension;
	}

	std::optional<ReflectionCubemap> ReflectionCubemap::Parse(std::span<const uint8_t> data, std::string& outError)
	{
		const auto fail = [&](std::string reason) {
			outError = std::move(reason);
			return std::nullopt;
		};
		if (data.size() < HeaderSize || !std::ranges::equal(Magic, data.first(Magic.size()), [](char a, uint8_t b) { return static_cast<uint8_t>(a) == b; }))
			return fail("not a reflection cubemap file");
		if (const uint32_t version = ReadU32(&data[8]); version != Version)
			return fail(fmt::format("version {} is not supported (this engine reads version {}); bake the light again", version, Version));
		if (const uint32_t size = ReadU32(&data[12]), mips = ReadU32(&data[16]); size != Size || mips != MipCount)
			return fail(fmt::format("it has {} mip levels from {} x {} texels; this engine reads {} from {} x {}: bake the light again", mips, size, size, MipCount, Size, Size));
		if (const size_t expected = HeaderSize + GetTexelCount() * 4; data.size() != expected)
			return fail(fmt::format("it has {} bytes instead of {}", data.size(), expected));
		ReflectionCubemap cubemap;
		for (glm::length_t axis = 0; axis < 3; axis++)
		{
			cubemap.Position[axis] = std::bit_cast<float>(ReadU32(&data[20 + static_cast<size_t>(axis) * 4]));
			if (!std::isfinite(cubemap.Position[axis]) || std::abs(cubemap.Position[axis]) > MaxDistance)
				return fail("the place it was pictured from is not valid");
		}
		cubemap.InsideShare = std::bit_cast<float>(ReadU32(&data[32]));
		if (!(cubemap.InsideShare >= 0.0f && cubemap.InsideShare <= 1.0f))
			return fail("its share of insides is not in [0, 1]");
		cubemap.Texels.resize(GetTexelCount());
		const uint8_t* read = data.data() + HeaderSize;
		for (uint32_t& texel : cubemap.Texels)
		{
			texel = ReadU32(read);
			read += 4;
			if (!IsFinite(texel))
				return fail("its light is not finite");
		}
		return cubemap;
	}

	std::vector<uint8_t> ReflectionCubemap::Serialize() const
	{
		SV_CORE_ASSERT(Texels.size() == GetTexelCount(), "every texel of every mip level");
		std::vector<uint8_t> data(Magic.begin(), Magic.end());
		data.reserve(HeaderSize + Texels.size() * 4);
		WriteU32(data, Version);
		WriteU32(data, Size);
		WriteU32(data, MipCount);
		for (glm::length_t axis = 0; axis < 3; axis++)
			WriteU32(data, std::bit_cast<uint32_t>(Position[axis]));
		WriteU32(data, std::bit_cast<uint32_t>(InsideShare));
		for (const uint32_t texel : Texels)
			WriteU32(data, texel);
		return data;
	}

	uint32_t ReflectionCubemap::PackTexel(uint16_t red, uint16_t green, uint16_t blue)
	{
		return RoundHalf(red, 4) << RedShift | RoundHalf(green, 4) << GreenShift | RoundHalf(blue, 5) << BlueShift;
	}

	glm::vec3 ReflectionCubemap::UnpackTexel(uint32_t texel)
	{
		return {
			glm::unpackHalf1x16(static_cast<uint16_t>((texel >> RedShift & Mask11) << 4)),
			glm::unpackHalf1x16(static_cast<uint16_t>((texel >> GreenShift & Mask11) << 4)),
			glm::unpackHalf1x16(static_cast<uint16_t>((texel >> BlueShift & Mask10) << 5)),
		};
	}

}
