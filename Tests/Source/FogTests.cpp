#include <doctest/doctest.h>

#include <Suevite/Core/EnumNames.h>
#include <Suevite/Renderer/Fog.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>
#include <Suevite/Scene/SceneSerializer.h>

#include <glm/gtc/constants.hpp>

#include <cmath>
#include <limits>
#include <vector>

using namespace Suevite;

TEST_SUITE("Fog")
{
	TEST_CASE("The enabled fog with the highest priority applies, the lowest ID on ties, and none is no fog")
	{
		auto scene = CreateRef<Scene>();
		UUID selected = 1;
		CHECK_FALSE(ResolveFog(*scene, &selected));
		CHECK(selected == 0);
		auto high = scene->CreateEntityWithUUID(20, "HighID");
		auto low = scene->CreateEntityWithUUID(10, "LowID");
		high.AddComponent<FogComponent>().Density = 0.2f;
		low.AddComponent<FogComponent>().Density = 0.3f;
		REQUIRE(ResolveFog(*scene, &selected));
		CHECK(selected == 10);
		CHECK(ResolveFog(*scene)->Density == 0.3f);
		high.GetComponent<FogComponent>().Priority = 1;
		CHECK(ResolveFog(*scene)->Density == 0.2f);
		high.GetComponent<FogComponent>().Enabled = false;
		CHECK(ResolveFog(*scene)->Density == 0.3f);
		CHECK(ResolveFog(*Scene::Copy(scene))->Density == 0.3f);
		low.GetComponent<FogComponent>().Enabled = false;
		CHECK_FALSE(ResolveFog(*scene));
	}

	TEST_CASE("Fog patches out of range are refused whole, and every field survives a scene file")
	{
		Scene scene;
		auto entity = scene.CreateEntity();
		const auto* info = ComponentRegistry::Find("Fog");
		REQUIRE(info);
		const nlohmann::json values = { { "Enabled", false }, { "Priority", 3 }, { "Color", { 0.25, 0.5, 4.0 } }, { "Density", 0.5 }, { "Height", -8.0 }, { "HeightFalloff", 0.25 }, { "StartDistance", 2.0 }, { "MaxOpacity", 0.75 }, { "SkyAmount", 0.5 }, { "LightScattering", 2.0 }, { "Anisotropy", -0.5 }, { "Volumetric", true }, { "VolumetricDistance", 32.0 } };
		std::string error;
		REQUIRE_MESSAGE(info->Deserialize(entity, values, error), error);
		const auto before = info->Serialize(entity);
		CHECK(before == values);
		for (const nlohmann::json& patch : std::vector<nlohmann::json>{
				 { { "Color", { 0, -1, 0 } } }, { { "Color", { 0, 0, 65505 } } }, { { "Density", -0.1 } }, { { "Density", 11 } }, { { "Height", 1e7 } }, { { "Height", -1e7 } }, { { "HeightFalloff", -1 } }, { { "HeightFalloff", 11 } }, { { "StartDistance", -1 } }, { { "MaxOpacity", 1.1 } }, { { "SkyAmount", -0.1 } }, { { "LightScattering", 101 } }, { { "Anisotropy", 0.95 } }, { { "Anisotropy", -0.95 } }, { { "VolumetricDistance", 0.5 } }, { { "VolumetricDistance", 1001 } }, { { "Density", 1 }, { "Volumetric", 1 } }, { { "Priority", -1 } }, { { "Unknown", 1 } } })
		{
			CAPTURE(patch.dump());
			CHECK_FALSE(info->Deserialize(entity, patch, error));
			CHECK_FALSE(error.empty());
			CHECK(info->Serialize(entity) == before);
		}
		Scene loaded;
		REQUIRE(SceneSerializer::DeserializeScene(loaded, SceneSerializer::SerializeScene(scene), error));
		CHECK(info->Serialize(loaded.GetEntityByUUID(entity.GetUUID())) == before);

		FogComponent invalid;
		CHECK(ValidateFog(invalid).empty());
		invalid.Density = std::numeric_limits<float>::quiet_NaN();
		CHECK(ValidateFog(invalid).find("Density") != std::string::npos);
	}

	TEST_CASE("The closed-form optical depth is the integral of the density along the ray")
	{
		FogComponent fog;
		fog.Density = 0.07f;
		fog.Height = 3.0f;
		fog.StartDistance = 4.0f;
		for (const float falloff : { 0.0f, 0.001f, 0.2f, 3.0f })
			for (const float height : { -20.0f, 2.9f, 3.0f, 12.0f })
				for (const float slope : { -0.9f, -0.2f, -1e-7f, 0.0f, 1e-4f, 0.3f, 1.0f })
					for (const float to : { 1.0f, 5.0f, 60.0f })
					{
						CAPTURE(falloff);
						CAPTURE(height);
						CAPTURE(slope);
						CAPTURE(to);
						fog.HeightFalloff = falloff;
						const glm::vec3 direction(std::sqrt(1.0f - slope * slope), slope, 0.0f);
						double expected = 0.0;
						constexpr int Steps = 20000;
						const double from = std::min(fog.StartDistance, to), step = (to - from) / Steps;
						for (int i = 0; i < Steps; i++)
							expected += fog.Density * std::exp(-falloff * std::max(height + slope * (from + (i + 0.5) * step) - fog.Height, 0.0)) * step;
						CHECK(FogOpticalDepth(fog, { 5.0f, height, 1.0f }, direction, 0.0f, to) == doctest::Approx(expected).epsilon(0.001));
					}
	}

	TEST_CASE("Fog stays finite and additive from far below the ground to far above it")
	{
		FogComponent fog;
		fog.Density = FogComponent::MaxDensity;
		fog.HeightFalloff = FogComponent::MaxDensity;
		const glm::vec3 origin(0.0f, -100000.0f, 0.0f), up(0.0f, 1.0f, 0.0f);
		const float whole = FogOpticalDepth(fog, origin, up, 0.0f, 200000.0f);
		CHECK(std::isfinite(whole));
		CHECK(whole == doctest::Approx(FogOpticalDepth(fog, origin, up, 0.0f, 70000.0f) + FogOpticalDepth(fog, origin, up, 70000.0f, 200000.0f)));
		CHECK(FogOpacity(whole) == 1.0f);
		CHECK(FogOpacity(0.0f) == 0.0f);
		// The plain formula gives 0 here.
		CHECK(FogOpacity(1e-9f) == doctest::Approx(1e-9f));
		CHECK(FogOpacity(0.00999f) == doctest::Approx(FogOpacity(0.01001f)).epsilon(0.003));
	}

	TEST_CASE("The phase function spreads all of the light, forward with a positive anisotropy")
	{
		for (const float anisotropy : { -0.9f, -0.3f, 0.0f, 0.6f, 0.9f })
		{
			CAPTURE(anisotropy);
			double total = 0.0;
			constexpr int Steps = 20000;
			for (int i = 0; i < Steps; i++)
				total += FogPhase(-1.0f + (static_cast<float>(i) + 0.5f) * 2.0f / Steps, anisotropy) * 2.0 / Steps * 2.0 * glm::pi<double>();
			CHECK(total == doctest::Approx(1.0).epsilon(0.002));
		}
		CHECK(FogPhase(1.0f, 0.6f) > FogPhase(-1.0f, 0.6f));
		CHECK(FogPhase(1.0f, -0.6f) < FogPhase(-1.0f, -0.6f));
	}

	TEST_CASE("The volume's slices cover its range, denser near the camera")
	{
		CHECK(FogSliceDistance(0.0f, 60.0f) == 0.0f);
		CHECK(FogSliceDistance(1.0f, 60.0f) == doctest::Approx(60.0f));
		float width = 0.0f;
		for (int i = 0; i < 64; i++)
		{
			const float a = static_cast<float>(i) / 64, b = static_cast<float>(i + 1) / 64;
			const float next = FogSliceDistance(b, 60.0f) - FogSliceDistance(a, 60.0f);
			CHECK(next > width);
			width = next;
			CHECK(FogSliceCoordinate(FogSliceDistance(b, 60.0f), 60.0f) == doctest::Approx(b));
		}
	}
}
