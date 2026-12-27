#include "Suevite/Renderer/IrradianceVolumes.h"

#include "Suevite/Asset/IrradianceProbes.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <glm/gtc/packing.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace Suevite {

	namespace {

		// Keep in sync with Include/IrradianceVolumes.glsl.
		constexpr uint32_t TilesPerRow = 64;
		constexpr float MinVisibility = 0.05f;
		constexpr float InvalidWeight = 1e-6f;
		// What a point is moved off its surface before it is compared with the probes' distances, as a share of the smallest
		// spacing: those are blurred by about as much, and a surface must not hide itself.
		constexpr float NormalOffset = 0.25f;

		constexpr uint32_t IrradianceTile = IrradianceProbes::IrradianceTexels + 2;
		constexpr uint32_t DistanceTile = IrradianceProbes::DistanceTexels + 2;
		// Vulkan devices take textures of 16384 texels.
		constexpr uint32_t MaxTiles = 16384 / DistanceTile * TilesPerRow;

		float SmallestSpacing(const IrradianceProbes& probes)
		{
			const glm::vec3 spacing = probes.GetSpacing();
			return std::min({ spacing.x, spacing.y, spacing.z });
		}

		// Bilinear filtering of one probe's map, continued across its folded edges.
		template<typename Fetch>
		auto SampleMap(const glm::vec3& direction, uint32_t size, const Fetch& fetch)
		{
			const glm::vec2 place = (Octahedral::Encode(direction) * 0.5f + 0.5f) * static_cast<float>(size) - 0.5f;
			const glm::vec2 corner = glm::floor(place);
			const glm::vec2 share = place - corner;
			const auto at = [&](int x, int y) { return fetch(Octahedral::WrapTexel(static_cast<int>(corner.x) + x, static_cast<int>(corner.y) + y, size)); };
			return glm::mix(glm::mix(at(0, 0), at(1, 0), share.x), glm::mix(at(0, 1), at(1, 1), share.x), share.y);
		}

		// The light of one volume at a point given in meters from its lowest corner; directions in its space too.
		glm::vec3 SampleVolume(const IrradianceProbes& probes, const glm::vec3& position, const glm::vec3& surfaceNormal, const glm::vec3& normal)
		{
			const glm::vec3 spacing = probes.GetSpacing();
			const glm::vec3 last(probes.Counts - 1u);
			const glm::vec3 offsetPosition = position + surfaceNormal * (NormalOffset * SmallestSpacing(probes));
			const glm::vec3 grid = glm::clamp(offsetPosition / spacing - 0.5f, glm::vec3(0.0f), last);
			const glm::vec3 base = glm::floor(grid);
			const glm::vec3 share = grid - base;
			glm::vec3 sum(0.0f);
			float weights = 0.0f;
			for (uint32_t i = 0; i < 8; i++)
			{
				const glm::vec3 corner(static_cast<float>(i & 1), static_cast<float>(i >> 1 & 1), static_cast<float>(i >> 2));
				const glm::vec3 probe = glm::min(base + corner, last);
				const glm::vec3 place = (probe + 0.5f) * spacing;
				const size_t index = static_cast<size_t>(probe.x) + (static_cast<size_t>(probe.y) + static_cast<size_t>(probe.z) * probes.Counts.y) * probes.Counts.x;
				const glm::vec3 trilinear = glm::mix(1.0f - share, share, corner);

				// Probes behind the surface count less, but not nothing: their neighbors may be hidden.
				const glm::vec3 toProbe = place - position;
				const float facing = glm::dot(toProbe, normal) / std::max(glm::length(toProbe), 1e-4f) * 0.5f + 0.5f;
				float weight = facing * facing + 0.2f;

				const glm::vec3 fromProbe = offsetPosition - place;
				const float distance = glm::length(fromProbe);
				if (distance > 1e-4f)
				{
					const glm::vec2 moments = SampleMap(fromProbe / distance, IrradianceProbes::DistanceTexels, [&](const glm::uvec2& texel) {
						const uint16_t* values = &probes.Distance[index * IrradianceProbes::DistanceValues + (texel.y * IrradianceProbes::DistanceTexels + texel.x) * size_t{ 2 }];
						return glm::vec2(values[0], values[1]) / 65535.0f;
					});
					// Chebyshev's bound on how much of what the probe sees that way is at least as far.
					const float beyond = distance / probes.GetDistanceLimit() - moments.x;
					if (beyond > 0.0f)
					{
						const float variance = std::abs(moments.y - moments.x * moments.x);
						const float visible = variance / std::max(variance + beyond * beyond, 1e-10f);
						weight *= std::max(visible * visible * visible, MinVisibility);
					}
				}
				// Little light comes from what is mostly hidden, without a visible edge where it goes.
				if (weight < 0.2f)
					weight *= weight * weight / 0.04f;
				weight *= trilinear.x * trilinear.y * trilinear.z * std::max(static_cast<float>(probes.Valid[index]), InvalidWeight);

				sum += weight * SampleMap(normal, IrradianceProbes::IrradianceTexels, [&](const glm::uvec2& texel) {
						   const uint16_t* values = &probes.Irradiance[index * IrradianceProbes::IrradianceValues + (texel.y * IrradianceProbes::IrradianceTexels + texel.x) * size_t{ 3 }];
						   return glm::vec3(glm::unpackHalf1x16(values[0]), glm::unpackHalf1x16(values[1]), glm::unpackHalf1x16(values[2]));
					   });
				weights += weight;
			}
			return sum / std::max(weights, 1e-20f);
		}

		// One probe map with its border into an atlas of `components` values per texel.
		template<typename Write>
		void WriteTile(uint32_t tile, uint32_t size, uint32_t components, std::vector<uint16_t>& atlas, const Write& write)
		{
			const uint32_t side = size + 2;
			const size_t left = size_t{ tile % TilesPerRow } * side, top = size_t{ tile / TilesPerRow } * side;
			for (uint32_t y = 0; y < side; y++)
				for (uint32_t x = 0; x < side; x++)
					write(Octahedral::WrapTexel(static_cast<int>(x) - 1, static_cast<int>(y) - 1, size), &atlas[((top + y) * TilesPerRow * side + left + x) * components]);
		}

	}

	std::string ValidateIrradianceVolume(const IrradianceVolumeComponent& volume)
	{
		struct Range
		{
			const char* Name;
			float Value, Min, Max;
		};
		constexpr float MinSize = 0.01f;
		const Range ranges[] = {
			{ "Size", volume.Size.x, MinSize, IrradianceProbes::MaxSize },
			{ "Size", volume.Size.y, MinSize, IrradianceProbes::MaxSize },
			{ "Size", volume.Size.z, MinSize, IrradianceProbes::MaxSize },
			{ "Spacing", volume.Spacing, IrradianceVolumeComponent::MinSpacing, IrradianceVolumeComponent::MaxSpacing },
			{ "Intensity", volume.Intensity, 0.0f, IrradianceVolumeComponent::MaxIntensity },
			{ "BlendDistance", volume.BlendDistance, 0.0f, IrradianceVolumeComponent::MaxBlendDistance },
		};
		const auto invalid = std::ranges::find_if(ranges, [](const Range& range) { return !std::isfinite(range.Value) || range.Value < range.Min || range.Value > range.Max; });
		return invalid == std::end(ranges) ? std::string() : fmt::format("{} {} must be in [{}, {}]", invalid->Name, invalid->Value, invalid->Min, invalid->Max);
	}

	ProbeGrid GetProbeGrid(const IrradianceVolumeComponent& volume, const glm::mat4& world)
	{
		ProbeGrid grid;
		grid.Size = volume.Size * glm::vec3(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
		for (glm::length_t axis = 0; axis < 3; axis++)
		{
			// The tolerance keeps rounding from adding a probe to a size that is a multiple of the spacing.
			const float cells = std::ceil(grid.Size[axis] / volume.Spacing - 1e-3f);
			// The cast must not overflow; ValidateGrid refuses what is too many.
			grid.Counts[axis] = static_cast<uint32_t>(std::clamp(cells, 1.0f, 1e6f));
		}
		return grid;
	}

	std::string DescribeBakeProblem(const IrradianceVolumeComponent& volume, const glm::mat4& world, const IrradianceProbes* probes)
	{
		if (!probes)
			return "is not baked: it does nothing until lighting.bake has run";
		const ProbeGrid grid = GetProbeGrid(volume, world);
		const bool resized = glm::any(glm::greaterThan(glm::abs(grid.Size - probes->Size), grid.Size * 1e-3f));
		if (!resized && grid.Counts == probes->Counts)
			return {};
		return fmt::format("was baked as {}x{}x{} probes over {:.2f} x {:.2f} x {:.2f} m and is now {}x{}x{} over {:.2f} x {:.2f} x {:.2f} m: run lighting.bake again", probes->Counts.x, probes->Counts.y, probes->Counts.z, probes->Size.x, probes->Size.y, probes->Size.z, grid.Counts.x, grid.Counts.y, grid.Counts.z, grid.Size.x, grid.Size.y, grid.Size.z);
	}

	std::optional<glm::mat4> GetVolumeFrame(const glm::mat4& world)
	{
		const glm::vec3 x(world[0]), y(world[1]);
		const glm::vec3 z = glm::cross(x, y);
		const float lengthX = glm::length(x), lengthZ = glm::length(z);
		const glm::vec3 center(world[3]);
		if (!(lengthX > 1e-6f && lengthZ > 1e-12f) || !std::isfinite(lengthX + lengthZ + center.x + center.y + center.z))
			return std::nullopt;
		// Sheared or mirrored parents leave some rotation: baking and drawing agree on it, which is all that counts.
		const glm::vec3 right = x / lengthX, forward = z / lengthZ;
		return glm::mat4(glm::vec4(right, 0.0f), glm::vec4(glm::cross(forward, right), 0.0f), glm::vec4(forward, 0.0f), glm::vec4(center, 1.0f));
	}

	AABB PlacedIrradianceVolume::GetBounds() const
	{
		const glm::vec3 reach = Probes->Size * 0.5f + BlendDistance;
		const glm::mat3 rotation(Frame);
		const glm::vec3 extents = glm::abs(rotation[0]) * reach.x + glm::abs(rotation[1]) * reach.y + glm::abs(rotation[2]) * reach.z;
		return { glm::vec3(Frame[3]) - extents, glm::vec3(Frame[3]) + extents };
	}

	std::vector<PlacedIrradianceVolume> CollectIrradianceVolumes(Scene& scene, const ProbesResolver& resolve)
	{
		std::vector<PlacedIrradianceVolume> volumes;
		for (const entt::entity handle : scene.GetAllEntitiesWith<IrradianceVolumeComponent>())
		{
			Entity entity(handle, &scene);
			const auto& volume = entity.GetComponent<IrradianceVolumeComponent>();
			if (!volume.Enabled || !ValidateIrradianceVolume(volume).empty())
				continue;
			const auto frame = GetVolumeFrame(scene.GetWorldTransform(entity));
			if (!frame)
				continue;
			if (Ref<const IrradianceProbes> probes = resolve(entity.GetUUID(), volume))
				volumes.push_back({ entity.GetUUID(), volume.Priority, *frame, volume.Intensity, volume.BlendDistance, std::move(probes) });
		}
		std::ranges::sort(volumes, [](const auto& a, const auto& b) { return a.Priority != b.Priority ? a.Priority > b.Priority : a.Entity < b.Entity; });
		return volumes;
	}

	glm::vec4 SampleIrradiance(std::span<const PlacedIrradianceVolume> volumes, const glm::vec3& position, const glm::vec3& surfaceNormal, const glm::vec3& normal)
	{
		glm::vec4 light(0.0f);
		for (const PlacedIrradianceVolume& volume : volumes)
		{
			const glm::mat3 toVolume = glm::transpose(glm::mat3(volume.Frame));
			const glm::vec3 local = toVolume * (position - glm::vec3(volume.Frame[3])) + volume.Probes->Size * 0.5f;
			const float outside = glm::length(glm::max(glm::max(-local, local - volume.Probes->Size), glm::vec3(0.0f)));
			const float share = (1.0f - light.a) * std::clamp(1.0f - (outside - 1e-3f) / std::max(volume.BlendDistance, 1e-3f), 0.0f, 1.0f);
			if (share <= 0.0f)
				continue;
			light += glm::vec4(SampleVolume(*volume.Probes, local, toVolume * surfaceNormal, toVolume * normal) * volume.Intensity, 1.0f) * share;
		}
		return light;
	}

	nvrhi::TextureHandle IrradianceVolumeAtlas::CreateAtlas(uint32_t width, uint32_t height, nvrhi::Format format, const char* name) const
	{
		nvrhi::TextureDesc desc;
		desc.width = width;
		desc.height = height;
		desc.format = format;
		desc.debugName = name;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		return m_Device->createTexture(desc);
	}

	bool IrradianceVolumeAtlas::Initialize(nvrhi::IDevice* device)
	{
		m_Device = device;
		m_IrradianceFallback = CreateAtlas(1, 1, nvrhi::Format::RGBA16_FLOAT, "ProbeIrradianceFallback");
		m_DistanceFallback = CreateAtlas(1, 1, nvrhi::Format::RG16_UNORM, "ProbeDistanceFallback");
		if (m_IrradianceFallback && m_DistanceFallback)
			return true;
		SV_CORE_ERROR("SceneRenderer: failed to create the light probes' fallback textures");
		return false;
	}

	bool IrradianceVolumeAtlas::Prepare(nvrhi::ICommandList* commands, std::span<const PlacedIrradianceVolume> volumes)
	{
		std::vector<Entry> entries;
		uint32_t tiles = 0;
		for (const PlacedIrradianceVolume& volume : volumes)
			if (std::ranges::find(entries, volume.Probes, &Entry::Probes) == entries.end())
			{
				entries.push_back({ volume.Probes, tiles });
				tiles += volume.Probes->GetProbeCount();
			}
		if (std::ranges::equal(entries, m_Entries, {}, &Entry::Probes, &Entry::Probes))
			return !m_Failed;
		m_Entries = std::move(entries);
		m_Irradiance = m_Distance = nullptr;
		m_Failed = false;
		if (tiles == 0)
			return true;
		if (tiles <= MaxTiles)
		{
			const uint32_t rows = (tiles + TilesPerRow - 1) / TilesPerRow;
			m_Irradiance = CreateAtlas(TilesPerRow * IrradianceTile, rows * IrradianceTile, nvrhi::Format::RGBA16_FLOAT, "ProbeIrradiance");
			m_Distance = CreateAtlas(TilesPerRow * DistanceTile, rows * DistanceTile, nvrhi::Format::RG16_UNORM, "ProbeDistance");
		}
		if (!m_Irradiance || !m_Distance)
		{
			SV_CORE_ERROR("SceneRenderer: cannot create the textures of {} light probes{}", tiles, tiles > MaxTiles ? fmt::format(": a scene's enabled IrradianceVolumes hold at most {} together", MaxTiles) : std::string());
			m_Irradiance = m_Distance = nullptr;
			m_Failed = true;
			return false;
		}
		const nvrhi::TextureDesc& irradianceDesc = m_Irradiance->getDesc();
		const nvrhi::TextureDesc& distanceDesc = m_Distance->getDesc();
		std::vector<uint16_t> irradiance(size_t{ irradianceDesc.width } * irradianceDesc.height * 4);
		std::vector<uint16_t> distance(size_t{ distanceDesc.width } * distanceDesc.height * 2);
		for (const Entry& entry : m_Entries)
		{
			const IrradianceProbes& probes = *entry.Probes;
			for (uint32_t probe = 0; probe < probes.GetProbeCount(); probe++)
			{
				const uint16_t valid = glm::packHalf1x16(static_cast<float>(probes.Valid[probe]));
				WriteTile(entry.FirstTile + probe, IrradianceProbes::IrradianceTexels, 4, irradiance, [&](const glm::uvec2& from, uint16_t* to) {
					std::copy_n(&probes.Irradiance[size_t{ probe } * IrradianceProbes::IrradianceValues + (from.y * IrradianceProbes::IrradianceTexels + from.x) * size_t{ 3 }], 3, to);
					to[3] = valid;
				});
				WriteTile(entry.FirstTile + probe, IrradianceProbes::DistanceTexels, 2, distance, [&](const glm::uvec2& from, uint16_t* to) {
					std::copy_n(&probes.Distance[size_t{ probe } * IrradianceProbes::DistanceValues + (from.y * IrradianceProbes::DistanceTexels + from.x) * size_t{ 2 }], 2, to);
				});
			}
		}
		commands->writeTexture(m_Irradiance, 0, 0, irradiance.data(), size_t{ irradianceDesc.width } * 8);
		commands->writeTexture(m_Distance, 0, 0, distance.data(), size_t{ distanceDesc.width } * 4);
		return true;
	}

	GpuIrradianceVolume IrradianceVolumeAtlas::Describe(const PlacedIrradianceVolume& volume) const
	{
		const auto entry = std::ranges::find(m_Entries, volume.Probes, &Entry::Probes);
		SV_CORE_ASSERT(entry != m_Entries.end(), "Prepare was given the volume");
		const IrradianceProbes& probes = *volume.Probes;
		const glm::mat3 toVolume = glm::transpose(glm::mat3(volume.Frame));
		const glm::vec3 offset = probes.Size * 0.5f - toVolume * glm::vec3(volume.Frame[3]);
		GpuIrradianceVolume data{};
		for (glm::length_t row = 0; row < 3; row++)
			data.Rows[static_cast<size_t>(row)] = glm::vec4(glm::vec3(volume.Frame[row]), offset[row]);
		data.Spacing = glm::vec4(probes.GetSpacing(), volume.Intensity);
		data.Counts = glm::uvec4(probes.Counts, entry->FirstTile);
		data.Params = glm::vec4(volume.BlendDistance, probes.GetDistanceLimit(), NormalOffset * SmallestSpacing(probes), 0.0f);
		return data;
	}

}
