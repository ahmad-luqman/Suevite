#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Core/UUID.h"
#include "Suevite/Math/AABB.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Suevite {

	class Scene;
	struct IrradianceProbes;
	struct IrradianceVolumeComponent;

	// Shared validation for authored components: the problem, or empty.
	std::string ValidateIrradianceVolume(const IrradianceVolumeComponent& volume);

	// The probes a volume's component asks for.
	struct ProbeGrid
	{
		glm::uvec3 Counts;
		glm::vec3 Size; // The box in meters, with the entity's scale.
	};
	ProbeGrid GetProbeGrid(const IrradianceVolumeComponent& volume, const glm::mat4& world);
	// Why the volume does not light its box as its component says ("is not baked: ..."), or empty. Null: no baked light.
	std::string DescribeBakeProblem(const IrradianceVolumeComponent& volume, const glm::mat4& world, const IrradianceProbes* probes);
	// The volume's own space, centered on the entity: its rotation and place without its scale. nullopt for a scale of zero.
	std::optional<glm::mat4> GetVolumeFrame(const glm::mat4& world);

	// A volume with its baked light, placed in the world.
	struct PlacedIrradianceVolume
	{
		UUID Entity = 0;
		uint32_t Priority = 0;
		glm::mat4 Frame = glm::mat4(1.0f);
		float Intensity = 1.0f;
		float BlendDistance = 0.0f;
		Ref<const IrradianceProbes> Probes;

		// Where its light reaches, in the world.
		AABB GetBounds() const;
	};
	// Where a volume's light comes from, by entity and by its component.
	using ProbesResolver = std::function<Ref<const IrradianceProbes>(UUID entity, const IrradianceVolumeComponent& volume)>;
	// The enabled volumes that have light, the first being the one that counts most.
	std::vector<PlacedIrradianceVolume> CollectIrradianceVolumes(Scene& scene, const ProbesResolver& resolve);
	// The CPU's version of SampleIrradiance in Include/IrradianceVolumes.glsl, the tests' oracle. rgb: irradiance over pi from
	// the volumes, a: how much of the light they decide.
	glm::vec4 SampleIrradiance(std::span<const PlacedIrradianceVolume> volumes, const glm::vec3& position, const glm::vec3& surfaceNormal, const glm::vec3& normal);

	inline constexpr uint32_t MaxDrawnIrradianceVolumes = 4;

	// IrradianceVolumeData in Include/Common.glsl.
	struct GpuIrradianceVolume
	{
		std::array<glm::vec4, 3> Rows; // World to meters from the box's lowest corner.
		glm::vec4 Spacing;             // xyz: between probes, w: intensity
		glm::uvec4 Counts;             // xyz: probes along each axis, w: the first one's tile
		glm::vec4 Params;              // blend distance, distance limit, normal offset
	};
	static_assert(sizeof(GpuIrradianceVolume) == 96);

	// The probes of every volume in the scene, on the GPU: two atlases with one tile per probe, made again when the set of
	// baked files changes.
	class IrradianceVolumeAtlas
	{
	public:
		bool Initialize(nvrhi::IDevice* device);
		// Uploads what `volumes` need. False when that fails, logged once until the set changes.
		bool Prepare(nvrhi::ICommandList* commands, std::span<const PlacedIrradianceVolume> volumes);
		// `volume` must be one Prepare was given.
		GpuIrradianceVolume Describe(const PlacedIrradianceVolume& volume) const;
		// Single unwritten texels while there are no volumes, so that descriptors are valid.
		nvrhi::ITexture* GetIrradiance() const { return m_Irradiance ? m_Irradiance : m_IrradianceFallback; }
		nvrhi::ITexture* GetDistance() const { return m_Distance ? m_Distance : m_DistanceFallback; }

	private:
		struct Entry
		{
			Ref<const IrradianceProbes> Probes;
			uint32_t FirstTile = 0;
		};

		nvrhi::TextureHandle CreateAtlas(uint32_t width, uint32_t height, nvrhi::Format format, const char* name) const;

		nvrhi::IDevice* m_Device = nullptr;
		nvrhi::TextureHandle m_IrradianceFallback, m_DistanceFallback, m_Irradiance, m_Distance;
		// Each file once, however many volumes share it.
		std::vector<Entry> m_Entries;
		bool m_Failed = false;
	};

}
