#include "Suevite/Asset/IrradianceProbes.h"

#include "Suevite/Core/Assert.h"
#include "Suevite/Core/FileSystem.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <bit>
#include <cmath>

namespace Suevite {

	namespace {

		// Little-endian: the magic, the version, Counts, Size, then Valid, Irradiance and Distance.
		constexpr std::string_view Magic = "SVPROBES";
		constexpr uint32_t Version = 1;
		constexpr size_t HeaderSize = 8 + 4 + 3 * 4 + 3 * 4;
		constexpr size_t BytesPerProbe = 1 + size_t{ IrradianceProbes::IrradianceValues + IrradianceProbes::DistanceValues } * 2;
		// The largest finite half float; larger bit patterns are infinite, not a number or negative.
		constexpr uint16_t MaxHalf = 0x7bff;

		uint16_t ReadU16(const uint8_t* data)
		{
			return static_cast<uint16_t>(data[0] | data[1] << 8);
		}

		uint32_t ReadU32(const uint8_t* data)
		{
			return uint32_t{ ReadU16(data) } | uint32_t{ ReadU16(data + 2) } << 16;
		}

		void WriteU16(std::vector<uint8_t>& out, uint16_t value)
		{
			out.push_back(static_cast<uint8_t>(value & 0xff));
			out.push_back(static_cast<uint8_t>(value >> 8));
		}

		void WriteU32(std::vector<uint8_t>& out, uint32_t value)
		{
			WriteU16(out, static_cast<uint16_t>(value & 0xffff));
			WriteU16(out, static_cast<uint16_t>(value >> 16));
		}

		glm::vec2 Fold(const glm::vec2& point)
		{
			return { (1.0f - std::abs(point.y)) * (point.x >= 0.0f ? 1.0f : -1.0f), (1.0f - std::abs(point.x)) * (point.y >= 0.0f ? 1.0f : -1.0f) };
		}

	}

	void IrradianceProbes::Allocate()
	{
		const size_t probes = GetProbeCount();
		Valid.assign(probes, 1);
		Irradiance.assign(probes * IrradianceValues, 0);
		Distance.assign(probes * DistanceValues, UINT16_MAX);
	}

	uint32_t IrradianceProbes::GetInvalidCount() const
	{
		return static_cast<uint32_t>(std::ranges::count(Valid, uint8_t{ 0 }));
	}

	bool IrradianceProbes::IsProbesFile(const std::string& path)
	{
		return FileSystem::GetLowercaseExtension(FileSystem::PathFromUtf8(path)) == Extension;
	}

	std::string IrradianceProbes::ValidateGrid(const glm::uvec3& counts, const glm::vec3& size)
	{
		for (glm::length_t axis = 0; axis < 3; axis++)
		{
			if (counts[axis] < MinPerAxis || counts[axis] > MaxPerAxis)
				return fmt::format("{} probes along {}, which takes {} to {}", counts[axis], "XYZ"[axis], MinPerAxis, MaxPerAxis);
			if (!std::isfinite(size[axis]) || size[axis] <= 0.0f || size[axis] > MaxSize)
				return fmt::format("a size of {} along {}, which must be above 0 and at most {}", size[axis], "XYZ"[axis], MaxSize);
		}
		// At most 128 cubed: no overflow.
		if (const uint32_t probes = counts.x * counts.y * counts.z; probes > MaxProbes)
			return fmt::format("{} probes ({} x {} x {}), and a volume holds at most {}", probes, counts.x, counts.y, counts.z, MaxProbes);
		return {};
	}

	std::optional<IrradianceProbes> IrradianceProbes::Parse(std::span<const uint8_t> data, std::string& outError)
	{
		const auto fail = [&](std::string reason) {
			outError = std::move(reason);
			return std::nullopt;
		};
		if (data.size() < HeaderSize || !std::ranges::equal(Magic, data.first(Magic.size()), [](char a, uint8_t b) { return static_cast<uint8_t>(a) == b; }))
			return fail("not a light probe file");
		if (const uint32_t version = ReadU32(&data[8]); version != Version)
			return fail(fmt::format("version {} is not supported (this engine reads version {}); bake the light again", version, Version));
		IrradianceProbes probes;
		for (glm::length_t axis = 0; axis < 3; axis++)
		{
			probes.Counts[axis] = ReadU32(&data[12 + static_cast<size_t>(axis) * 4]);
			probes.Size[axis] = std::bit_cast<float>(ReadU32(&data[24 + static_cast<size_t>(axis) * 4]));
		}
		if (const std::string problem = ValidateGrid(probes.Counts, probes.Size); !problem.empty())
			return fail("it has " + problem);
		// Before allocating: a file cannot claim more than it holds.
		if (const size_t expected = HeaderSize + probes.GetProbeCount() * BytesPerProbe; data.size() != expected)
			return fail(fmt::format("it has {} bytes instead of {}", data.size(), expected));
		probes.Allocate();
		const uint8_t* read = data.data() + HeaderSize;
		for (uint8_t& valid : probes.Valid)
		{
			valid = *read++;
			if (valid > 1)
				return fail("a probe is neither valid nor invalid");
		}
		for (uint16_t& value : probes.Irradiance)
		{
			value = ReadU16(read);
			read += 2;
			if (value > MaxHalf)
				return fail("its light is negative or not finite");
		}
		for (uint16_t& value : probes.Distance)
		{
			value = ReadU16(read);
			read += 2;
		}
		return probes;
	}

	std::vector<uint8_t> IrradianceProbes::Serialize() const
	{
		SV_CORE_ASSERT(Valid.size() == GetProbeCount() && Irradiance.size() == Valid.size() * IrradianceValues && Distance.size() == Valid.size() * DistanceValues, "the arrays match Counts");
		std::vector<uint8_t> data(Magic.begin(), Magic.end());
		data.reserve(HeaderSize + Valid.size() * BytesPerProbe);
		WriteU32(data, Version);
		for (glm::length_t axis = 0; axis < 3; axis++)
			WriteU32(data, Counts[axis]);
		for (glm::length_t axis = 0; axis < 3; axis++)
			WriteU32(data, std::bit_cast<uint32_t>(Size[axis]));
		data.insert(data.end(), Valid.begin(), Valid.end());
		for (const uint16_t value : Irradiance)
			WriteU16(data, value);
		for (const uint16_t value : Distance)
			WriteU16(data, value);
		return data;
	}

	namespace Octahedral {

		glm::vec2 Encode(const glm::vec3& direction)
		{
			const glm::vec2 point = glm::vec2(direction) / (std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z));
			return direction.z >= 0.0f ? point : Fold(point);
		}

		glm::vec3 Decode(const glm::vec2& point)
		{
			const float z = 1.0f - std::abs(point.x) - std::abs(point.y);
			return glm::normalize(glm::vec3(z >= 0.0f ? point : Fold(point), z));
		}

		glm::vec3 TexelDirection(uint32_t x, uint32_t y, uint32_t size)
		{
			return Decode((glm::vec2(x, y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f);
		}

		glm::uvec2 WrapTexel(int x, int y, uint32_t size)
		{
			const int last = static_cast<int>(size) - 1;
			SV_CORE_ASSERT(x >= -1 && y >= -1 && x <= last + 1 && y <= last + 1, "one texel outside at most");
			// Each side is folded in its middle: a step over it comes back in mirrored along it. At a corner both happen.
			if (y < 0 || y > last)
			{
				x = last - x;
				y = std::clamp(y, 0, last);
			}
			if (x < 0 || x > last)
			{
				y = last - y;
				x = std::clamp(x, 0, last);
			}
			return { x, y };
		}

	}

}
