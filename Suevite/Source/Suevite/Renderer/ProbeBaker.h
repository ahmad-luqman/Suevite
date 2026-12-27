#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Core/UUID.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Suevite {

	class Scene;
	struct IrradianceProbes;
	struct ReflectionCubemap;

	// What a probe sees: six square pictures looking along the axes, which cover every direction once.
	namespace ProbeCapture {

		constexpr uint32_t FaceSize = 32;
		constexpr uint32_t FaceCount = 6;
		constexpr float NearClip = 0.01f;
		constexpr float FarClip = 1000.0f;
		constexpr uint32_t SampleCount = FaceSize * FaceSize * FaceCount;

		struct Sample
		{
			// The light arriving, or black for the inside of something.
			glm::vec3 Radiance = glm::vec3(0.0f);
			float Distance = 0.0f; // Infinite for the sky.
			bool Inside = false;   // The back of a surface that has none.
		};

		// The camera's axes for a face: right, up and forward.
		glm::mat3 FaceAxes(uint32_t face);
		// The direction through a pixel's center, 1 long along the camera's axis: times a view depth it is the way to the point.
		glm::vec3 PixelRay(uint32_t face, uint32_t x, uint32_t y);
		// Turns the samples (face by face, top row first) into a probe's light, distances and validity.
		void Project(std::span<const Sample> samples, IrradianceProbes& probes, uint32_t probe);
		// Gives the probes inside geometry the light of the closest others.
		void FillInvalid(IrradianceProbes& probes);

	}

	struct ProbeBakeSettings
	{
		static constexpr uint32_t MaxBounces = 8;
		// How many surfaces light may come off on its way to a probe. Each takes as long as the first.
		uint32_t Bounces = 3;
		// What to bake. Reflection probes picture the volumes' new light, or without them the light they already have.
		bool IrradianceVolumes = true;
		bool ReflectionProbes = true;
	};

	struct BakedIrradianceVolume
	{
		UUID Entity = 0;
		Ref<const IrradianceProbes> Probes;
	};

	struct BakedReflectionProbe
	{
		UUID Entity = 0;
		Ref<const ReflectionCubemap> Cubemap;
	};

	struct BakedLighting
	{
		std::vector<BakedIrradianceVolume> Volumes;
		std::vector<BakedReflectionProbe> Reflections;
	};

	// Removes what is not there to stay from a copy of a scene, and with it what hangs from it: dynamic and kinematic bodies,
	// characters, animated models and entities, unless they carry an irradiance volume or a
	// reflection probe. Also particles, fog and
	// post-processing. Returns how many entities went.
	uint32_t PrepareBakeScene(Scene& scene);

	// Pictures the scene's lasting parts from each probe of its enabled irradiance volumes, then from its enabled reflection
	// probes. Waits for the GPU, up to minutes for thousands of probes. nullopt, with a reason, when it fails or there is nothing
	// to bake. The scene itself does not change.
	std::optional<BakedLighting> BakeLighting(nvrhi::IDevice* device, const Ref<Scene>& scene, const ProbeBakeSettings& settings, std::string& outError);

}
