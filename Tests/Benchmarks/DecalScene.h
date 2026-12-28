#pragma once

#include "WorldScene.h"

#include "Suevite/Renderer/Decals.h"

namespace SueviteBenchmark::Decals {

	inline constexpr uint32_t Width = 1920, Height = 1080;
	inline constexpr uint32_t WarmupFrames = 20, SampleFrames = 60;
	inline constexpr uint32_t Boxes = 400;
	inline constexpr uint32_t SpreadDecals = 1000, StackedDecals = 32;

	enum class Amount
	{
		None,
		// Marks all over the place, more than are drawn at once.
		Spread,
		// Every one over the whole picture.
		Stacked
	};

	// A floor with boxes seen from above, so that every pixel is a surface decals show on.
	template<Amount Decals>
	void BuildScene(Suevite::Scene& scene)
	{
		using namespace Suevite;
		uint64_t id = 1;
		const auto create = [&](const char* name) { return scene.CreateEntityWithUUID(UUID(id++), name); };
		const auto part = [](uint32_t i, uint32_t step, uint32_t count) { return static_cast<float>(i * step % count) / static_cast<float>(count); };
		const auto addBox = [&](const glm::vec3& position, const glm::vec3& scale) {
			Entity box = create("Box");
			box.GetTransform().Translation = position;
			box.GetTransform().Scale = scale;
			box.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
			box.AddComponent<MaterialComponent>();
		};
		addBox({ 0, -0.5f, 0 }, { 80, 1, 80 });
		for (uint32_t i = 0; i < Boxes; i++)
		{
			const uint32_t row = i / 20;
			addBox({ part(i, 7, 20) * 38.0f - 19.0f, 0.4f, static_cast<float>(row) * 1.9f - 19.0f }, glm::vec3(0.8f));
		}
		Entity sun = create("Sun");
		sun.GetTransform().SetRotationEuler(glm::radians(glm::vec3(-55, 20, 0)));
		sun.AddComponent<DirectionalLightComponent>();
		Entity camera = create("Camera");
		camera.AddComponent<CameraComponent>();
		camera.GetTransform().Translation = { 0, 16, 9 };
		camera.GetTransform().SetRotationEuler(glm::radians(glm::vec3(-65, 0, 0)));

		const uint32_t count = Decals == Amount::Spread ? SpreadDecals : Decals == Amount::Stacked ? StackedDecals
																								   : 0;
		for (uint32_t i = 0; i < count; i++)
		{
			Entity entity = create("Decal");
			entity.GetTransform().SetRotationEuler(glm::radians(glm::vec3(-90, part(i, 137, 360) * 360.0f, 0)));
			auto& decal = entity.AddComponent<DecalComponent>();
			decal.AlbedoMap = i % 2 == 0 ? "Assets/Textures/Blood.png" : "Assets/Textures/Scratch.png";
			decal.NormalMap = "Assets/Textures/Ripples.png";
			if (Decals == Amount::Stacked)
			{
				decal.Size = { 120, 120, 4 };
				decal.Opacity = 0.1f;
			}
			else
				entity.GetTransform().Translation = { part(i, 37, 1000) * 26.0f - 13.0f, 0.4f, part(i, 611, 997) * 18.0f - 10.0f };
		}
	}

	inline std::string Check(Suevite::Scene& scene)
	{
		return scene.GetEntityCount() >= Boxes + 3 ? std::string() : "the decal workload is incomplete";
	}
	inline std::string CheckMeasured(Suevite::Scene& scene, nlohmann::json& report)
	{
		report["entities"] = scene.GetEntityCount();
		return Check(scene);
	}

	template<Amount Decals>
	std::string ValidateRenderedWorkload(const Suevite::SceneRendererStatistics& stats)
	{
		const uint32_t expected = Decals == Amount::Spread ? Suevite::MaxSceneDecals : Decals == Amount::Stacked ? StackedDecals
																												 : 0;
		if (stats.Decals != expected)
			return fmt::format("decals drawn: expected {}, got {}", expected, stats.Decals);
		return {};
	}

}
