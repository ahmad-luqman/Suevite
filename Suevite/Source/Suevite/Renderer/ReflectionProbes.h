#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Core/UUID.h"
#include "Suevite/Math/AABB.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace Suevite {

	class Scene;
	struct ReflectionCubemap;
	struct ReflectionProbeComponent;

	// Shared validation for authored components: the problem, or empty.
	std::string ValidateReflectionProbe(const ReflectionProbeComponent& probe);
	// Half the box in meters, in the space of GetVolumeFrame.
	glm::vec3 GetProbeHalfSize(const ReflectionProbeComponent& probe, const glm::mat4& world);
	// Where a probe's component wants its picture taken: meters from the box's middle, in the space of GetVolumeFrame.
	glm::vec3 GetCapturePosition(const ReflectionProbeComponent& probe, const glm::mat4& world);
	// Why the probe does not reflect its surroundings as it should ("is not baked: ..."), or empty. Null: no picture.
	std::string DescribeBakeProblem(const ReflectionProbeComponent& probe, const glm::mat4& world, const ReflectionCubemap* cubemap);

	// A probe with its picture, placed in the world.
	struct PlacedReflectionProbe
	{
		UUID Entity = 0;
		uint32_t Priority = 0;
		glm::mat4 Frame = glm::mat4(1.0f);
		// The box whose sides are taken for the walls that the picture shows.
		glm::vec3 HalfSize = glm::vec3(0.5f);
		float Intensity = 1.0f;
		float BlendDistance = 0.0f;
		Ref<const ReflectionCubemap> Cubemap;

		// Where it is reflected, in the world.
		AABB GetBounds() const;
	};
	// Where a probe's picture comes from, by entity and by its component.
	using ReflectionResolver = std::function<Ref<const ReflectionCubemap>(UUID entity, const ReflectionProbeComponent& probe)>;
	// The enabled probes that have a picture, the first being the one that counts most.
	std::vector<PlacedReflectionProbe> CollectReflectionProbes(Scene& scene, const ReflectionResolver& resolve);

	// What a surface takes from one probe.
	struct ReflectionLookup
	{
		size_t Probe = 0;
		glm::vec3 Direction = glm::vec3(0.0f); // In the probe's space.
		float Level = 0.0f;                    // Mip level.
		float Share = 0.0f;                    // Of the reflection.
	};
	// The CPU's version of SampleReflection in Include/ReflectionProbes.glsl, the tests' oracle, up to the texture itself.
	std::vector<ReflectionLookup> LookUpReflection(std::span<const PlacedReflectionProbe> probes, const glm::vec3& position, const glm::vec3& direction, float roughness);

	inline constexpr uint32_t MaxDrawnReflectionProbes = 8;
	// Each takes 2 MiB of GPU memory; past them, those that count least are left out.
	inline constexpr uint32_t MaxSceneReflectionProbes = 64;

	// ReflectionProbeData in Include/Common.glsl.
	struct GpuReflectionProbe
	{
		std::array<glm::vec4, 3> Rows; // World to meters from the box's middle.
		glm::vec4 HalfSize;            // w: intensity
		glm::vec4 Capture;             // xyz: where the picture was taken, w: its place in the array
		glm::vec4 Params;              // blend distance
	};
	static_assert(sizeof(GpuReflectionProbe) == 96);

	// The pictures of the scene's probes on the GPU: one cube array, made again when the set of baked files changes.
	class ReflectionProbeArray
	{
	public:
		bool Initialize(nvrhi::IDevice* device);
		// Uploads what `probes` need, removing from the end those past MaxSceneReflectionProbes files. False when that fails, logged
		// once until the set changes.
		bool Prepare(nvrhi::ICommandList* commands, std::vector<PlacedReflectionProbe>& probes);
		// `probe` must be one that Prepare left.
		GpuReflectionProbe Describe(const PlacedReflectionProbe& probe) const;
		// A single unwritten cube while there are no probes, so that descriptors are valid.
		nvrhi::ITexture* GetTexture() const { return m_Texture ? m_Texture : m_Fallback; }

	private:
		nvrhi::TextureHandle CreateArray(uint32_t size, uint32_t mips, uint32_t cubes, const char* name) const;

		nvrhi::IDevice* m_Device = nullptr;
		nvrhi::TextureHandle m_Fallback, m_Texture;
		// Each file once, however many probes share it; in the order of the array.
		std::vector<Ref<const ReflectionCubemap>> m_Cubemaps;
		bool m_Failed = false;
		bool m_ReportedTooMany = false;
	};

}
