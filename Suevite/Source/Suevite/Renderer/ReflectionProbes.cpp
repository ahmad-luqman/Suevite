#include "Suevite/Renderer/ReflectionProbes.h"

#include "Suevite/Asset/ReflectionCubemap.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Renderer/IrradianceVolumes.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace Suevite {

	static_assert(MaxDrawnReflectionProbes <= MaxSceneReflectionProbes);

	std::string ValidateReflectionProbe(const ReflectionProbeComponent& probe)
	{
		struct Range
		{
			const char* Name;
			float Value, Min, Max;
		};
		constexpr float MinSize = 0.01f;
		constexpr float MaxSize = ReflectionCubemap::MaxDistance;
		const Range ranges[] = {
			{ "Size", probe.Size.x, MinSize, MaxSize },
			{ "Size", probe.Size.y, MinSize, MaxSize },
			{ "Size", probe.Size.z, MinSize, MaxSize },
			{ "Intensity", probe.Intensity, 0.0f, ReflectionProbeComponent::MaxIntensity },
			{ "BlendDistance", probe.BlendDistance, 0.0f, ReflectionProbeComponent::MaxBlendDistance },
		};
		const auto invalid = std::ranges::find_if(ranges, [](const Range& range) { return !std::isfinite(range.Value) || range.Value < range.Min || range.Value > range.Max; });
		if (invalid != std::end(ranges))
			return fmt::format("{} {} must be in [{}, {}]", invalid->Name, invalid->Value, invalid->Min, invalid->Max);
		for (glm::length_t axis = 0; axis < 3; axis++)
			if (!(std::abs(probe.Offset[axis]) < probe.Size[axis] * 0.5f))
				return fmt::format("Offset {} along {} must be inside the box, less than {} from its middle", probe.Offset[axis], "XYZ"[axis], probe.Size[axis] * 0.5f);
		return {};
	}

	static glm::vec3 GetScale(const glm::mat4& world)
	{
		return { glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])) };
	}

	glm::vec3 GetProbeHalfSize(const ReflectionProbeComponent& probe, const glm::mat4& world)
	{
		return probe.Size * GetScale(world) * 0.5f;
	}

	glm::vec3 GetCapturePosition(const ReflectionProbeComponent& probe, const glm::mat4& world)
	{
		return probe.Offset * GetScale(world);
	}

	std::string DescribeBakeProblem(const ReflectionProbeComponent& probe, const glm::mat4& world, const ReflectionCubemap* cubemap)
	{
		if (!cubemap)
			return "is not baked: it does nothing until lighting.bake has run";
		const glm::vec3 wanted = GetCapturePosition(probe, world);
		// A box that changed only moves the walls its picture is projected onto.
		if (const float moved = glm::length(wanted - cubemap->Position); moved > 1e-3f * std::max(1.0f, glm::length(wanted)))
			return fmt::format("was pictured {:.2f} m from where its Offset is now: run lighting.bake again", moved);
		if (cubemap->IsInsideGeometry())
			return fmt::format("was pictured from inside something ({:.0f} percent of what it saw are insides): change its Offset and run lighting.bake again", cubemap->InsideShare * 100.0f);
		return {};
	}

	AABB PlacedReflectionProbe::GetBounds() const
	{
		const glm::vec3 reach = HalfSize + BlendDistance;
		const glm::mat3 rotation(Frame);
		const glm::vec3 extents = glm::abs(rotation[0]) * reach.x + glm::abs(rotation[1]) * reach.y + glm::abs(rotation[2]) * reach.z;
		return { glm::vec3(Frame[3]) - extents, glm::vec3(Frame[3]) + extents };
	}

	std::vector<PlacedReflectionProbe> CollectReflectionProbes(Scene& scene, const ReflectionResolver& resolve)
	{
		std::vector<PlacedReflectionProbe> probes;
		for (const entt::entity handle : scene.GetAllEntitiesWith<ReflectionProbeComponent>())
		{
			Entity entity(handle, &scene);
			const auto& probe = entity.GetComponent<ReflectionProbeComponent>();
			if (!probe.Enabled || !ValidateReflectionProbe(probe).empty())
				continue;
			const glm::mat4 world = scene.GetWorldTransform(entity);
			const auto frame = GetVolumeFrame(world);
			if (!frame)
				continue;
			if (Ref<const ReflectionCubemap> cubemap = resolve(entity.GetUUID(), probe))
				probes.push_back({ entity.GetUUID(), probe.Priority, *frame, GetProbeHalfSize(probe, world), probe.Intensity, probe.BlendDistance, std::move(cubemap) });
		}
		std::ranges::sort(probes, [](const auto& a, const auto& b) { return a.Priority != b.Priority ? a.Priority > b.Priority : a.Entity < b.Entity; });
		return probes;
	}

	std::vector<ReflectionLookup> LookUpReflection(std::span<const PlacedReflectionProbe> probes, const glm::vec3& position, const glm::vec3& direction, float roughness)
	{
		std::vector<ReflectionLookup> lookups;
		float taken = 0.0f;
		for (size_t i = 0; i < probes.size(); i++)
		{
			const PlacedReflectionProbe& probe = probes[i];
			const glm::mat3 toProbe = glm::transpose(glm::mat3(probe.Frame));
			const glm::vec3 local = toProbe * (position - glm::vec3(probe.Frame[3]));
			const float outside = glm::length(glm::max(glm::abs(local) - probe.HalfSize, glm::vec3(0.0f)));
			const float share = (1.0f - taken) * std::clamp(1.0f - (outside - 1e-3f) / std::max(probe.BlendDistance, 1e-3f), 0.0f, 1.0f);
			if (share <= 0.0f)
				continue;
			taken += share;
			const glm::vec3 from = glm::clamp(local, -probe.HalfSize, probe.HalfSize);
			const glm::vec3 ray = toProbe * direction;
			float distance = 1e30f;
			for (glm::length_t axis = 0; axis < 3; axis++)
				distance = std::min(distance, (probe.HalfSize[axis] - (ray[axis] < 0.0f ? -from[axis] : from[axis])) / std::max(std::abs(ray[axis]), 1e-6f));
			glm::vec3 lookup = from + ray * distance - probe.Cubemap->Position;
			const float seen = glm::length(lookup);
			if (seen < 1e-4f)
				lookup = ray;
			// A wall that is closer to the surface than to the picture's place blurs less.
			const float closer = std::clamp(distance / std::max(seen, 1e-4f), 0.0f, 1.0f);
			lookups.push_back({ i, glm::normalize(lookup), roughness * glm::mix(closer, 1.0f, roughness) * static_cast<float>(ReflectionCubemap::MipCount - 1), share });
		}
		return lookups;
	}

	nvrhi::TextureHandle ReflectionProbeArray::CreateArray(uint32_t size, uint32_t mips, uint32_t cubes, const char* name) const
	{
		nvrhi::TextureDesc desc;
		desc.width = desc.height = size;
		desc.arraySize = cubes * ReflectionCubemap::FaceCount;
		desc.mipLevels = mips;
		desc.dimension = nvrhi::TextureDimension::TextureCubeArray;
		desc.format = nvrhi::Format::R11G11B10_FLOAT;
		desc.debugName = name;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		return m_Device->createTexture(desc);
	}

	bool ReflectionProbeArray::Initialize(nvrhi::IDevice* device)
	{
		m_Device = device;
		m_Fallback = CreateArray(1, 1, 1, "ReflectionProbesFallback");
		if (!m_Fallback)
			SV_CORE_ERROR("SceneRenderer: failed to create the reflection probes' fallback texture");
		return m_Fallback != nullptr;
	}

	bool ReflectionProbeArray::Prepare(nvrhi::ICommandList* commands, std::vector<PlacedReflectionProbe>& probes)
	{
		std::vector<Ref<const ReflectionCubemap>> cubemaps;
		const auto tooMany = std::ranges::find_if(probes, [&](const PlacedReflectionProbe& probe) {
			if (std::ranges::find(cubemaps, probe.Cubemap) != cubemaps.end())
				return false;
			if (cubemaps.size() == MaxSceneReflectionProbes)
				return true;
			cubemaps.push_back(probe.Cubemap);
			return false;
		});
		const bool overflows = tooMany != probes.end();
		if (overflows && !m_ReportedTooMany)
			SV_CORE_WARN("SceneRenderer: more than {} enabled ReflectionProbes have pictures of their own; the {} that count least are left out", MaxSceneReflectionProbes, std::distance(tooMany, probes.end()));
		m_ReportedTooMany = overflows;
		probes.erase(tooMany, probes.end());

		if (cubemaps == m_Cubemaps)
			return !m_Failed;
		m_Cubemaps = std::move(cubemaps);
		m_Texture = nullptr;
		m_Failed = false;
		if (m_Cubemaps.empty())
			return true;
		m_Texture = CreateArray(ReflectionCubemap::Size, ReflectionCubemap::MipCount, static_cast<uint32_t>(m_Cubemaps.size()), "ReflectionProbes");
		if (!m_Texture)
		{
			SV_CORE_ERROR("SceneRenderer: cannot create the texture of {} reflection probes", m_Cubemaps.size());
			m_Failed = true;
			return false;
		}
		for (uint32_t cube = 0; cube < m_Cubemaps.size(); cube++)
			for (uint32_t mip = 0; mip < ReflectionCubemap::MipCount; mip++)
				for (uint32_t face = 0; face < ReflectionCubemap::FaceCount; face++)
					commands->writeTexture(m_Texture, cube * ReflectionCubemap::FaceCount + face, mip, &m_Cubemaps[cube]->Texels[ReflectionCubemap::GetOffset(mip, face)], size_t{ ReflectionCubemap::GetMipSize(mip) } * sizeof(uint32_t));
		return true;
	}

	GpuReflectionProbe ReflectionProbeArray::Describe(const PlacedReflectionProbe& probe) const
	{
		const auto cubemap = std::ranges::find(m_Cubemaps, probe.Cubemap);
		SV_CORE_ASSERT(cubemap != m_Cubemaps.end(), "Prepare left the probe");
		const glm::vec3 offset = -(glm::transpose(glm::mat3(probe.Frame)) * glm::vec3(probe.Frame[3]));
		GpuReflectionProbe data{};
		for (glm::length_t row = 0; row < 3; row++)
			data.Rows[static_cast<size_t>(row)] = glm::vec4(glm::vec3(probe.Frame[row]), offset[row]);
		data.HalfSize = glm::vec4(probe.HalfSize, probe.Intensity);
		data.Capture = glm::vec4(probe.Cubemap->Position, static_cast<float>(std::distance(m_Cubemaps.begin(), cubemap)));
		data.Params = glm::vec4(probe.BlendDistance, 0.0f, 0.0f, 0.0f);
		return data;
	}

}
