#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "FailingDevice.h"
#include "GPUFixture.h"

#include "../Source/TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Project/Project.h>
#include <Suevite/Renderer/Fog.h>
#include <Suevite/Renderer/SceneRenderer.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

using namespace Suevite;

namespace {

	constexpr uint32_t Size = 128;
	using Pixels = std::vector<uint8_t>;

	float ToSrgb(float linear)
	{
		linear = std::clamp(linear, 0.0f, 1.0f);
		return 255.0f * (linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f);
	}

	glm::vec3 At(const Pixels& pixels, uint32_t x, uint32_t y)
	{
		const size_t offset = (size_t{ y } * Size + x) * 4;
		return { pixels[offset], pixels[offset + 1], pixels[offset + 2] };
	}

	bool Shows(const glm::vec3& pixel, const glm::vec3& linear, float tolerance = 2.0f)
	{
		return std::abs(pixel.r - ToSrgb(linear.r)) <= tolerance && std::abs(pixel.g - ToSrgb(linear.g)) <= tolerance && std::abs(pixel.b - ToSrgb(linear.b)) <= tolerance;
	}

	int LargestDifference(const Pixels& a, const Pixels& b)
	{
		int largest = 0;
		for (size_t i = 0; i < a.size(); i++)
			largest = std::max(largest, std::abs(int{ a[i] } - int{ b[i] }));
		return largest;
	}

	// Black surroundings, no light but what a test adds, colors as they are: what is seen is a surface's own color and fog.
	struct Stage
	{
		SueviteTest::TempProject Project{ "FogGPU" };
		Scope<GraphicsDevice> Graphics = CreateTestGraphics();
		nvrhi::RefCountPtr<Tests::FailingDevice> Device = nvrhi::RefCountPtr<Tests::FailingDevice>::Create(new Tests::FailingDevice(Graphics->GetDevice()));
		Scope<SceneRenderer> Renderer = CreateScope<SceneRenderer>(Device);
		Scene World;
		Entity FogEntity;
		RenderCamera Camera;

		Stage()
		{
			AssetManager::Clear();
			REQUIRE(Renderer->Initialize());
			Renderer->SetViewportSize(Size, Size);
			auto& sky = World.CreateEntity("Sky").AddComponent<SkyLightComponent>();
			sky.Intensity = 0.0f;
			sky.ShowBackground = false;
			auto& post = World.CreateEntity("Post").AddComponent<PostProcessComponent>();
			post.Tonemap = Tonemapper::None;
			post.BloomEnabled = false;
			post.SSAOEnabled = false;
			Project.WriteFile("Assets/Unlit.bshader", "#pragma lighting unlit\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface) {}\n");
			Project.WriteFile("Assets/Unlit.bmaterial", R"({"Version":1,"Shader":"Assets/Unlit.bshader","AlbedoColor":[1,0.25,0,1]})");
			Project.WriteFile("Assets/Glass.bmaterial", R"({"Version":1,"Shader":"Assets/Unlit.bshader","AlbedoColor":[1,0.25,0,0.5],"AlphaMode":"Blend"})");
			FogEntity = World.CreateEntity("Fog");
			FogEntity.AddComponent<FogComponent>();
			Look({ 0.0f, 2.0f, 5.0f }, { 0.0f, 2.0f, 0.0f });
		}
		~Stage()
		{
			CHECK(Graphics->GetValidationErrorCount() == 0);
			Renderer.reset();
			AssetManager::Clear();
		}

		FogComponent& Fog() { return FogEntity.GetComponent<FogComponent>(); }
		void Look(const glm::vec3& from, const glm::vec3& at, bool orthographic = false)
		{
			Camera.Position = from;
			Camera.View = glm::lookAt(from, at, glm::vec3(0.0f, 1.0f, 0.0f));
			Camera.Near = 0.1f;
			Camera.Far = 50.0f;
			Camera.Projection = orthographic ? glm::ortho(-3.0f, 3.0f, -3.0f, 3.0f, Camera.Near, Camera.Far) : glm::perspective(glm::radians(60.0f), 1.0f, Camera.Near, Camera.Far);
		}
		Entity Box(const glm::vec3& position, const glm::vec3& scale, const std::string& material = "Assets/Unlit.bmaterial")
		{
			Entity box = World.CreateEntity("Box");
			box.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
			box.GetTransform().Translation = position;
			box.GetTransform().Scale = scale;
			box.AddComponent<MaterialComponent>().Material = material;
			return box;
		}
		Pixels Draw()
		{
			Renderer->Render(World, Camera, 1.0f / 60.0f);
			REQUIRE_FALSE(Renderer->GetStatistics().Failed);
			Pixels pixels;
			uint32_t width = 0, height = 0;
			REQUIRE(Renderer->ReadOutputPixels(pixels, width, height));
			REQUIRE(pixels.size() == size_t{ Size } * Size * 4);
			return pixels;
		}
		// The color a point has behind the fog, by the CPU's version of the formulas (without a sun).
		glm::vec3 Expected(const glm::vec3& color, const glm::vec3& point)
		{
			const float distance = glm::distance(point, Camera.Position);
			const float opacity = std::min(FogOpacity(FogOpticalDepth(Fog(), Camera.Position, (point - Camera.Position) / distance, 0.0f, distance)), Fog().MaxOpacity);
			return color * (1.0f - opacity) + Fog().Color * opacity;
		}
		// The point a pixel's center shows at a view depth.
		glm::vec3 Point(uint32_t x, uint32_t y, float depth)
		{
			const glm::vec2 ndc((static_cast<float>(x) + 0.5f) / Size * 2.0f - 1.0f, 1.0f - (static_cast<float>(y) + 0.5f) / Size * 2.0f);
			glm::vec4 view = glm::inverse(Camera.Projection) * glm::vec4(ndc, 1.0f, 1.0f);
			view /= view.w;
			return glm::inverse(Camera.View) * glm::vec4(glm::vec3(view) * (depth / -view.z), 1.0f);
		}
	};

	const glm::vec3 s_Orange(1.0f, 0.25f, 0.0f);

}

TEST_CASE("Without effective fog the picture is the same to the bit")
{
	Stage stage;
	stage.Box({ 0.0f, 2.0f, 0.0f }, glm::vec3(2.0f));
	stage.Fog().Density = 0.2f;
	const Pixels foggy = stage.Draw();
	stage.Fog().Enabled = false;
	const Pixels clear = stage.Draw();
	CHECK(LargestDifference(foggy, clear) > 20);
	stage.Fog() = {};
	stage.Fog().Density = 0.0f;
	stage.Fog().Volumetric = true;
	CHECK(LargestDifference(stage.Draw(), clear) == 0);
	CHECK_FALSE(stage.Renderer->GetStatistics().VolumetricFog);
	stage.Fog() = {};
	stage.Fog().MaxOpacity = 0.0f;
	CHECK(LargestDifference(stage.Draw(), clear) == 0);
}

TEST_CASE("Height fog and unlit volumetric fog have the colors the formulas give, on surfaces and the background")
{
	Stage stage;
	// Its front is at z = 0, five meters away.
	stage.Box({ 0.0f, 2.0f, -0.5f }, { 3.0f, 3.0f, 1.0f });
	stage.Fog().Density = 0.15f;
	stage.Fog().Height = 1.0f;
	stage.Fog().HeightFalloff = 0.5f;
	stage.Fog().StartDistance = 1.0f;
	for (const bool volumetric : { false, true })
		for (const float range : { 3.0f, 20.0f, 1000.0f })
			for (const float maxOpacity : { 1.0f, 0.4f })
			{
				CAPTURE(volumetric);
				CAPTURE(range);
				CAPTURE(maxOpacity);
				stage.Fog().Volumetric = volumetric;
				stage.Fog().VolumetricDistance = range;
				stage.Fog().MaxOpacity = maxOpacity;
				const Pixels pixels = stage.Draw();
				CHECK(stage.Renderer->GetStatistics().VolumetricFog == volumetric);
				for (const uint32_t y : { 45u, 64u, 84u })
				{
					CAPTURE(y);
					const glm::vec3 pixel = At(pixels, 64, y);
					INFO("pixel: ", pixel.r, " ", pixel.g, " ", pixel.b);
					CHECK(Shows(pixel, stage.Expected(s_Orange, stage.Point(64, y, 5.0f))));
				}
				for (const uint32_t y : { 2u, 40u, 64u, 125u })
				{
					CAPTURE(y);
					const glm::vec3 pixel = At(pixels, 3, y);
					INFO("pixel: ", pixel.r, " ", pixel.g, " ", pixel.b);
					CHECK(Shows(pixel, stage.Expected(glm::vec3(0.0f), stage.Point(3, y, stage.Camera.Far))));
				}
			}
	stage.Fog().SkyAmount = 0.0f;
	CHECK(At(stage.Draw(), 3, 64) == glm::vec3(0.0f));
}

TEST_CASE("An orthographic camera's fog begins at its near plane")
{
	Stage stage;
	stage.Look({ 0.0f, 2.0f, 5.0f }, { 0.0f, 2.0f, 0.0f }, true);
	stage.Box({ 0.0f, 2.0f, -0.5f }, { 3.0f, 3.0f, 1.0f });
	stage.Fog().Density = 0.15f;
	stage.Fog().HeightFalloff = 0.0f;
	const float opacity = FogOpacity(0.15f * 4.9f);
	for (const bool volumetric : { false, true })
	{
		CAPTURE(volumetric);
		stage.Fog().Volumetric = volumetric;
		CHECK(Shows(At(stage.Draw(), 80, 50), s_Orange * (1.0f - opacity) + stage.Fog().Color * opacity));
	}
}

TEST_CASE("A blended surface gets the fog before it, over the fog behind it")
{
	Stage stage;
	stage.Box({ 0.0f, 2.0f, -0.5f }, { 3.0f, 3.0f, 1.0f }, "Assets/Glass.bmaterial");
	stage.Box({ 0.0f, 2.0f, -10.5f }, { 20.0f, 20.0f, 1.0f });
	stage.Fog().Density = 0.1f;
	stage.Fog().HeightFalloff = 0.0f;
	for (const bool volumetric : { false, true })
	{
		CAPTURE(volumetric);
		stage.Fog().Volumetric = volumetric;
		const glm::vec3 glass = stage.Expected(s_Orange, stage.Point(64, 64, 5.0f));
		const glm::vec3 behind = stage.Expected(s_Orange, stage.Point(64, 64, 15.0f));
		// Both faces of the box may be drawn; either way the result lies between the two fogged colors.
		const glm::vec3 pixel = At(stage.Draw(), 64, 64);
		INFO("pixel: ", pixel.r, " ", pixel.g, " ", pixel.b);
		CHECK(Shows(pixel, (glass + behind) * 0.5f, 3.0f));
	}
}

TEST_CASE("Particles fade into fog, and additive ones do not brighten it")
{
	Stage stage;
	Entity emitter = stage.World.CreateEntity("Particles");
	emitter.GetTransform().Translation = { 0.0f, 2.0f, 0.0f };
	auto& particles = emitter.AddComponent<ParticleEmitterComponent>();
	particles.Rate = 0.0f;
	particles.BurstCount = 1;
	particles.SpeedMin = particles.SpeedMax = 0.0f;
	particles.LifetimeMin = particles.LifetimeMax = 100.0f;
	particles.Duration = 100.0f;
	particles.StartSize = particles.EndSize = 3.0f;
	particles.StartColor = particles.EndColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	particles.Blend = ParticleBlendMode::Additive;
	stage.World.OnRuntimeStart();
	stage.World.OnUpdate(1.0f / 60.0f);
	stage.Fog().Density = 0.1f;
	stage.Fog().HeightFalloff = 0.0f;
	const glm::vec3 background = stage.Expected(glm::vec3(0.0f), stage.Point(64, 64, stage.Camera.Far));
	const glm::vec3 particle = stage.Expected(glm::vec3(0.0f), stage.Point(64, 64, 5.0f));
	REQUIRE_FALSE(Shows({ ToSrgb(background.r), ToSrgb(background.g), ToSrgb(background.b) }, particle, 20.0f));
	CHECK(Shows(At(stage.Draw(), 64, 64), background));
	CHECK(stage.Renderer->GetStatistics().Particles == 1);
	emitter.GetComponent<ParticleEmitterComponent>().Blend = ParticleBlendMode::Alpha;
	stage.World.OnUpdate(1.0f / 60.0f);
	const glm::vec3 pixel = At(stage.Draw(), 64, 64);
	INFO("pixel: ", pixel.r, " ", pixel.g, " ", pixel.b);
	CHECK(pixel.r < ToSrgb(background.r) - 10.0f);
	stage.World.OnRuntimeStop();
}

TEST_CASE("Local lights glow in volumetric fog and their shadows cut it, within the light's range")
{
	Stage stage;
	stage.Fog().Color = glm::vec3(0.0f);
	stage.Fog().Density = 0.05f;
	stage.Fog().HeightFalloff = 0.0f;
	stage.Fog().Anisotropy = 0.0f;
	Entity lamp = stage.World.CreateEntity("Lamp");
	lamp.GetTransform().Translation = { -1.5f, 2.0f, 0.0f };
	auto& light = lamp.AddComponent<PointLightComponent>();
	light.Color = { 1.0f, 0.5f, 0.0f };
	light.Intensity = 40.0f;
	light.Radius = 4.0f;
	light.CastShadows = true;
	// Height fog knows no local lights.
	CHECK(At(stage.Draw(), 32, 64) == glm::vec3(0.0f));

	stage.Fog().Volumetric = true;
	const Pixels open = stage.Draw();
	const glm::vec3 glow = At(open, 32, 64);
	CHECK(glow.r > 40.0f);
	CHECK(glow.r > glow.g);
	CHECK(glow.b == 0.0f);
	const float lit = At(open, 90, 64).r;
	CHECK(lit > 8.0f);
	CHECK(At(open, 126, 2) == glm::vec3(0.0f));

	// A thin wall beside the lamp, seen from its edge, leaves the fog behind it dark.
	stage.Box({ -0.8f, 2.0f, 0.0f }, { 0.05f, 6.0f, 6.0f });
	const float shadowed = At(stage.Draw(), 90, 64).r;
	CHECK(shadowed < lit * 0.5f);
	lamp.GetComponent<PointLightComponent>().CastShadows = false;
	CHECK(At(stage.Draw(), 90, 64).r == doctest::Approx(lit).epsilon(0.05));

	// A spot light's cone.
	lamp.RemoveComponent<PointLightComponent>();
	auto& spot = lamp.AddComponent<SpotLightComponent>();
	spot.Intensity = 40.0f;
	spot.Range = 6.0f;
	spot.InnerConeAngle = 10.0f;
	spot.OuterConeAngle = 15.0f;
	lamp.GetTransform().Translation = { 0.0f, 4.0f, 0.0f };
	lamp.GetTransform().SetRotationEuler({ -glm::radians(90.0f), 0.0f, 0.0f });
	stage.World.DestroyEntity(stage.World.FindEntityByName("Box"));
	const Pixels cone = stage.Draw();
	CHECK(At(cone, 64, 64).r > 10.0f);
	CHECK(At(cone, 110, 64).r < 2.0f);
	CHECK(At(cone, 64, 4).r < At(cone, 64, 64).r);
}

TEST_CASE("The sun lights fog by the phase function, and its shadows show in volumetric fog, from hidden casters too")
{
	Stage stage;
	stage.Fog().Color = glm::vec3(0.0f);
	stage.Fog().Density = 0.05f;
	stage.Fog().HeightFalloff = 0.0f;
	stage.Fog().Anisotropy = 0.5f;
	Entity sun = stage.World.CreateEntity("Sun");
	sun.GetTransform().SetRotationEuler({ 0.0f, glm::radians(90.0f), 0.0f }); // Travels along -X.
	auto& light = sun.AddComponent<DirectionalLightComponent>();
	light.Color = glm::vec3(1.0f);
	light.Intensity = 5.0f;
	// Straight ahead the light crosses the view at a right angle.
	const glm::vec3 center = stage.Point(64, 64, stage.Camera.Far) - stage.Camera.Position;
	const float phase = FogPhase(-glm::dot(glm::vec3(-1.0f, 0.0f, 0.0f), glm::normalize(center)), 0.5f);
	const float expected = 5.0f * phase * FogOpacity(0.05f * glm::length(center));
	const Pixels height = stage.Draw();
	CHECK(Shows(At(height, 64, 64), glm::vec3(expected)));
	// It travels towards the left, so it is seen brighter looking right, towards it.
	CHECK(At(height, 120, 64).r > At(height, 8, 64).r + 10.0f);
	stage.Fog().Volumetric = true;
	stage.Fog().VolumetricDistance = 30.0f;
	CHECK(LargestDifference(stage.Draw(), height) <= 3);

	// A large screen on the right shades everything to its left.
	stage.Box({ 12.0f, 2.0f, -5.0f }, { 0.5f, 60.0f, 60.0f });
	const Pixels shaded = stage.Draw();
	CHECK(At(shaded, 40, 64).r < At(height, 40, 64).r * 0.75f);
	stage.World.DestroyEntity(stage.World.FindEntityByName("Box"));

	// A caster hidden behind a wall, in light from the left: its shadow meets no surface at all, only the open air right of
	// the wall. Occlusion culling leaves such casters out unless there is fog to show it.
	sun.GetTransform().SetRotationEuler({ 0.0f, -glm::radians(90.0f), 0.0f });
	stage.Box({ -2.0f, 2.0f, -4.0f }, { 6.0f, 6.0f, 0.2f });
	const Pixels without = stage.Draw();
	stage.Box({ -2.0f, 2.0f, -7.0f }, { 1.0f, 3.0f, 3.0f });
	const Pixels culled = stage.Draw();
	CHECK(stage.Renderer->GetStatistics().OccludedSubmeshes == 1);
	CHECK(stage.Renderer->GetStatistics().ShadowCastersOccluded == 0);
	CHECK(At(culled, 90, 64).r < At(without, 90, 64).r - 2.0f);
	stage.Renderer->SetOcclusionCulling(false);
	CHECK(LargestDifference(stage.Draw(), culled) == 0);
	stage.Renderer->SetOcclusionCulling(true);
	// Height fog has no shadows, so there it still does.
	stage.Fog().Volumetric = false;
	stage.Draw();
	CHECK(stage.Renderer->GetStatistics().ShadowCastersOccluded == 1);
}

TEST_CASE("Volumetric fog repeats exactly, follows its quality, and survives a failed volume")
{
	Stage stage;
	stage.Box({ 0.0f, 2.0f, -0.5f }, { 1.0f, 1.0f, 1.0f });
	stage.Fog().Density = 0.1f;
	stage.Fog().Volumetric = true;
	Entity lamp = stage.World.CreateEntity("Lamp");
	lamp.GetTransform().Translation = { 1.0f, 3.0f, 1.0f };
	lamp.AddComponent<PointLightComponent>().Intensity = 20.0f;
	const Pixels first = stage.Draw();
	stage.Look({ 3.0f, 1.0f, 3.0f }, { 0.0f, 2.0f, 0.0f });
	stage.Draw();
	stage.Look({ 0.0f, 2.0f, 5.0f }, { 0.0f, 2.0f, 0.0f });
	CHECK(LargestDifference(stage.Draw(), first) == 0);

	stage.World.OnRuntimeStart();
	std::string error;
	REQUIRE(stage.World.SetGraphicsSettings({ { "VolumetricFogQuality", "Low" } }, error));
	const Pixels low = stage.Draw();
	CHECK(stage.Renderer->GetStatistics().VolumetricFog);
	CHECK(LargestDifference(low, first) > 0);
	CHECK(LargestDifference(low, first) <= 16);
	REQUIRE(stage.World.SetGraphicsSettings({ { "VolumetricFogQuality", "Off" } }, error));
	const Pixels off = stage.Draw();
	CHECK_FALSE(stage.Renderer->GetStatistics().VolumetricFog);
	stage.Fog().Volumetric = false;
	CHECK(LargestDifference(stage.Draw(), off) == 0);
	stage.Fog().Volumetric = true;

	stage.Device->FailTexture("FogAverage");
	REQUIRE(stage.World.SetGraphicsSettings({ { "VolumetricFogQuality", "High" } }, error));
	for (int i = 0; i < 3; i++)
	{
		stage.Renderer->Render(stage.World, stage.Camera, 1.0f / 60.0f);
		CHECK(stage.Renderer->GetStatistics().Failed);
	}
	// One attempt, not one a frame.
	CHECK(stage.Device->GetFailureCount() == 1);
	REQUIRE(stage.World.SetGraphicsSettings({ { "VolumetricFogQuality", "Off" } }, error));
	CHECK(LargestDifference(stage.Draw(), off) == 0);
	stage.Device->FailTexture({});
	REQUIRE(stage.World.SetGraphicsSettings({ { "VolumetricFogQuality", "High" } }, error));
	CHECK(LargestDifference(stage.Draw(), first) == 0);
	stage.World.OnRuntimeStop();

	// A component written by C++ past the registry's checks fails the frame instead of the GPU.
	stage.Fog().Density = -1.0f;
	stage.Renderer->Render(stage.World, stage.Camera, 1.0f / 60.0f);
	CHECK(stage.Renderer->GetStatistics().Failed);
	stage.Fog().Density = 0.1f;
	stage.Draw();
}
