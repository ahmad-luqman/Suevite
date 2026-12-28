#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "FailingDevice.h"
#include "GPUFixture.h"

#include "../Source/TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/ImageUtils.h>
#include <Suevite/Project/Project.h>
#include <Suevite/Renderer/Decals.h>
#include <Suevite/Renderer/SceneRenderer.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace Suevite;

namespace {

	constexpr uint32_t Size = 128;
	using Image = std::vector<glm::vec4>;

	// Lit by nothing but an ambient color of 1, so that the linear picture is the surfaces' albedo.
	struct Stage
	{
		SueviteTest::TempProject Project{ "DecalGPU" };
		Scope<GraphicsDevice> Graphics = CreateTestGraphics();
		nvrhi::RefCountPtr<Tests::FailingDevice> Device = nvrhi::RefCountPtr<Tests::FailingDevice>::Create(new Tests::FailingDevice(Graphics->GetDevice()));
		Scope<SceneRenderer> Renderer = CreateScope<SceneRenderer>(Device);
		Scene World;
		RenderCamera Camera;

		Stage()
		{
			AssetManager::Clear();
			REQUIRE(Renderer->Initialize());
			Renderer->SetViewportSize(Size, Size);
			auto& sky = World.CreateEntity("Sky").AddComponent<SkyLightComponent>();
			sky.Intensity = 0.0f;
			sky.ShowBackground = false;
			World.GetRendererSettings().AmbientColor = glm::vec3(1.0f);
			World.GetRendererSettings().SSAOEnabled = false;
			LookFrom({ 0.0f, 0.0f, 5.0f }, glm::vec3(0.0f));
		}
		~Stage()
		{
			CHECK(Graphics->GetValidationErrorCount() == 0);
			Renderer.reset();
			AssetManager::Clear();
		}

		void LookFrom(const glm::vec3& from, const glm::vec3& at)
		{
			Camera.Position = from;
			Camera.View = glm::lookAt(from, at, glm::vec3(0.0f, 1.0f, 0.0f));
			Camera.Near = 0.1f;
			Camera.Far = 50.0f;
			Camera.Projection = glm::perspective(glm::radians(45.0f), 1.0f, Camera.Near, Camera.Far);
		}
		// A slab whose front is at z 0 and fills the picture.
		Entity Wall(const glm::vec3& albedo = glm::vec3(0.2f, 0.4f, 0.6f))
		{
			Entity wall = World.CreateEntity("Wall");
			wall.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
			wall.GetTransform().Translation = { 0.0f, 0.0f, -0.5f };
			wall.GetTransform().Scale = { 6.0f, 6.0f, 1.0f };
			auto& material = wall.AddComponent<MaterialComponent>();
			material.AlbedoColor = glm::vec4(albedo, 1.0f);
			material.Roughness = 1.0f;
			return wall;
		}
		Entity Decal(const glm::vec3& position, const glm::vec3& size, const glm::vec3& color, const std::string& map = {})
		{
			Entity entity = World.CreateEntity("Decal");
			entity.GetTransform().Translation = position;
			auto& decal = entity.AddComponent<DecalComponent>();
			decal.Size = size;
			decal.AlbedoColor = color;
			decal.AlbedoMap = map;
			return entity;
		}
		std::string Picture(const std::string& name, uint32_t width, uint32_t height, const std::function<std::array<uint8_t, 4>(uint32_t x, uint32_t y)>& texel)
		{
			std::vector<uint8_t> pixels;
			for (uint32_t y = 0; y < height; y++)
				for (uint32_t x = 0; x < width; x++)
					for (const uint8_t value : texel(x, y))
						pixels.push_back(value);
			std::string error;
			REQUIRE_MESSAGE(WritePng(Project.GetDirectory() / "Assets" / name, pixels, width, height, error), error);
			return "Assets/" + name;
		}
		Image Draw(bool expectFailure = false)
		{
			Renderer->Render(World, Camera, 1.0f / 60.0f);
			REQUIRE(Renderer->GetStatistics().Failed == expectFailure);
			if (expectFailure)
				return {};
			nvrhi::TextureDesc desc;
			desc.width = desc.height = Size;
			desc.format = nvrhi::Format::RGBA16_FLOAT;
			const auto staging = Device->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
			const auto commands = Device->createCommandList({});
			nvrhi::TextureSlice slice;
			slice.width = slice.height = Size;
			slice.depth = 1;
			commands->open();
			commands->copyTexture(staging, nvrhi::TextureSlice(), Renderer->GetSceneColorTexture(), slice);
			commands->close();
			Device->executeCommandList(commands);
			REQUIRE(Device->waitForIdle());
			size_t pitch = 0;
			const auto* data = static_cast<const uint8_t*>(Device->mapStagingTexture(staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &pitch));
			REQUIRE(data);
			Image image(size_t{ Size } * Size);
			for (size_t i = 0; i < image.size(); i++)
			{
				std::array<uint16_t, 4> half{};
				std::memcpy(half.data(), data + i / Size * pitch + i % Size * sizeof(half), sizeof(half));
				image[i] = { glm::unpackHalf1x16(half[0]), glm::unpackHalf1x16(half[1]), glm::unpackHalf1x16(half[2]), glm::unpackHalf1x16(half[3]) };
			}
			Device->unmapStagingTexture(staging);
			return image;
		}
		// Where the ray through a pixel's middle meets the wall's front.
		glm::vec3 OnWall(uint32_t x, uint32_t y) const
		{
			const glm::mat4 inverse = glm::inverse(Camera.Projection * Camera.View);
			const glm::vec2 ndc((static_cast<float>(x) + 0.5f) / static_cast<float>(Size) * 2.0f - 1.0f, 1.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(Size) * 2.0f);
			const glm::vec4 far = inverse * glm::vec4(ndc, 1.0f, 1.0f);
			const glm::vec3 direction = glm::vec3(far) / far.w - Camera.Position;
			return Camera.Position - direction * (Camera.Position.z / direction.z);
		}
		glm::vec3 At(const Image& image, const glm::vec3& position) const
		{
			const glm::vec4 clip = Camera.Projection * Camera.View * glm::vec4(position, 1.0f);
			const glm::uvec2 pixel((glm::vec2(clip.x, -clip.y) / clip.w * 0.5f + 0.5f) * static_cast<float>(Size));
			return image[size_t{ pixel.y } * Size + pixel.x];
		}
	};

	bool Same(const Image& a, const Image& b)
	{
		return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::vec4)) == 0;
	}
	bool Near(const glm::vec3& a, const glm::vec3& b, float tolerance = 0.01f)
	{
		return glm::all(glm::lessThan(glm::abs(a - b), glm::vec3(tolerance)));
	}
	bool Near(const glm::vec4& a, const glm::vec3& b, float tolerance = 0.01f)
	{
		return Near(glm::vec3(a), b, tolerance);
	}

}

TEST_CASE("Decals that do not show leave every pixel as it was")
{
	Stage stage;
	stage.Wall();
	const Image without = stage.Draw();
	CHECK(Near(without[Size * Size / 2 + Size / 2], { 0.2f, 0.4f, 0.6f }));
	Entity decal = stage.Decal({ 0.0f, 0.0f, 3.0f }, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	CHECK(Same(stage.Draw(), without)); // In view, but it touches nothing.
	CHECK(stage.Renderer->GetStatistics().Decals == 1);
	decal.GetTransform().Translation = { 0.0f, 0.0f, 30.0f };
	CHECK(Same(stage.Draw(), without));
	CHECK(stage.Renderer->GetStatistics().Decals == 0);
	decal.GetTransform().Translation = glm::vec3(0.0f);
	CHECK_FALSE(Same(stage.Draw(), without));
	decal.GetComponent<DecalComponent>().Enabled = false;
	CHECK(Same(stage.Draw(), without));
}

TEST_CASE("Overlapping decals match the CPU's formulas at every pixel, with and without clusters")
{
	Stage stage;
	const glm::vec3 albedo(0.2f, 0.4f, 0.6f);
	stage.Wall(albedo);
	for (int i = 0; i < 40; i++)
	{
		const auto at = [&](int step, int count) { return static_cast<float>(i * step % count) / static_cast<float>(count); };
		Entity entity = stage.Decal({ at(7, 23) * 4.0f - 2.0f, at(5, 19) * 4.0f - 2.0f, at(3, 11) * 0.4f - 0.2f }, { 0.3f + at(11, 13), 0.2f + at(3, 17), 0.8f }, { at(1, 5), at(2, 7), at(3, 9) });
		entity.GetTransform().SetRotationEuler(glm::radians(glm::vec3(at(13, 29) * 90.0f - 45.0f, at(17, 31) * 120.0f - 60.0f, at(19, 37) * 360.0f)));
		auto& decal = entity.GetComponent<DecalComponent>();
		decal.Priority = static_cast<uint32_t>(i % 4);
		decal.Opacity = 0.3f + at(1, 3);
		decal.MaxAngle = 65.0f;
		decal.AlbedoStrength = i % 6 == 0 ? 0.5f : 1.0f;
	}
	const auto decals = CollectDecals(stage.World, [](const std::string&) { return nullptr; });
	REQUIRE(decals.size() == 40);
	const Image image = stage.Draw();
	CHECK(stage.Renderer->GetStatistics().Decals > 30);
	uint32_t wrong = 0, covered = 0;
	for (uint32_t y = 0; y < Size; y++)
		for (uint32_t x = 0; x < Size; x++)
		{
			glm::vec3 expected = albedo;
			for (const PlacedDecal& decal : decals)
				expected = glm::mix(expected, glm::vec3(decal.Data.Color), LookUpDecal(decal.Data, stage.OnWall(x, y), { 0.0f, 0.0f, 1.0f }).Share * decal.Data.Emissive.w);
			covered += expected != albedo ? 1 : 0;
			wrong += Near(image[size_t{ y } * Size + x], expected) ? 0 : 1;
		}
	CHECK(covered > Size * Size / 3);
	// Only on their borders may rounding decide otherwise.
	CHECK(wrong < Size * Size / 500);
	stage.Renderer->SetClusteredLighting(false);
	CHECK(Same(stage.Draw(), image));
}

TEST_CASE("Pictures are upright, cut out by their alpha, and never show at another's edges")
{
	Stage stage;
	const glm::vec3 albedo(0.2f, 0.4f, 0.6f);
	stage.Wall(albedo);
	// Red, green, blue and nothing in the quarters, from the top left. Where there is nothing, it is white.
	const std::string quarters = stage.Picture("Quarters.png", 64, 32, [](uint32_t x, uint32_t y) -> std::array<uint8_t, 4> {
		if (y < 16)
			return x < 32 ? std::array<uint8_t, 4>{ 255, 0, 0, 255 } : std::array<uint8_t, 4>{ 0, 255, 0, 255 };
		return x < 32 ? std::array<uint8_t, 4>{ 0, 0, 255, 255 } : std::array<uint8_t, 4>{ 255, 255, 255, 0 };
	});
	const std::string yellow = stage.Picture("Yellow.png", 128, 128, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 255, 255, 0, 255 }; });
	stage.Decal({ -1.0f, 0.0f, 0.0f }, { 1.6f, 1.6f, 0.2f }, glm::vec3(1.0f), quarters);
	Entity second = stage.Decal({ 1.0f, 0.0f, 0.0f }, { 1.6f, 1.6f, 0.2f }, glm::vec3(1.0f), yellow);
	const Image image = stage.Draw();
	CHECK(Near(stage.At(image, { -1.4f, 0.4f, 0.0f }), { 1.0f, 0.0f, 0.0f }));
	CHECK(Near(stage.At(image, { -0.6f, 0.4f, 0.0f }), { 0.0f, 1.0f, 0.0f }));
	CHECK(Near(stage.At(image, { -1.4f, -0.4f, 0.0f }), { 0.0f, 0.0f, 1.0f }));
	CHECK(Near(stage.At(image, { -0.6f, -0.4f, 0.0f }), albedo));
	// The cutout's white never lightens its border, and at the box's edge there is only the picture's own edge.
	for (uint32_t y = 0; y < Size; y++)
		for (uint32_t x = 0; x < Size; x++)
			if (const glm::vec3 on = stage.OnWall(x, y); on.x < 0.0f)
			{
				const glm::vec3 color = image[size_t{ y } * Size + x];
				REQUIRE(color.r + color.g + color.b < 1.3f);
			}
			else if (std::abs(on.x - 1.0f) < 0.78f && std::abs(on.y) < 0.78f)
				REQUIRE(Near(image[size_t{ y } * Size + x], { 1.0f, 1.0f, 0.0f }));

	// From far away the smallest mips decide.
	stage.LookFrom({ -1.0f, 0.0f, 45.0f }, { -1.0f, 0.0f, 0.0f });
	const glm::vec3 far = stage.At(stage.Draw(), { -1.0f, 0.0f, 0.0f });
	CHECK(far.r + far.g + far.b < 1.4f);
	stage.LookFrom({ 0.0f, 0.0f, 5.0f }, glm::vec3(0.0f));

	// Half transparent: half the picture's color, half the wall's.
	Entity veil = stage.Decal({ 0.0f, -1.4f, 0.0f }, glm::vec3(0.5f), glm::vec3(1.0f), stage.Picture("Veil.png", 8, 8, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 255, 0, 0, 128 }; }));
	CHECK(Near(stage.At(stage.Draw(), { 0.0f, -1.4f, 0.0f }), glm::mix(albedo, glm::vec3(1.0f, 0.0f, 0.0f), 128.0f / 255.0f)));
	stage.World.DestroyEntity(veil);

	// Another picture later goes beside the ones that are there, and one that is gone gives up its place.
	stage.Decal({ 0.0f, 1.4f, 0.0f }, glm::vec3(0.5f), glm::vec3(1.0f), stage.Picture("Red.png", 8, 8, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 255, 0, 0, 255 }; }));
	second.GetComponent<DecalComponent>().AlbedoMap = stage.Picture("Blue.png", 128, 128, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 0, 0, 255, 255 }; });
	const Image changed = stage.Draw();
	CHECK(Near(stage.At(changed, { 0.0f, 1.4f, 0.0f }), { 1.0f, 0.0f, 0.0f }));
	CHECK(Near(stage.At(changed, { 1.0f, 0.0f, 0.0f }), { 0.0f, 0.0f, 1.0f }));
	CHECK(Near(stage.At(changed, { -0.6f, 0.4f, 0.0f }), { 0.0f, 1.0f, 0.0f }));

	// Nothing holds on to a picture that no decal uses any more.
	const std::weak_ptr<TextureSource> blue = AssetManager::GetTexture("Assets/Blue.png");
	second.GetComponent<DecalComponent>().AlbedoMap = yellow;
	stage.Draw();
	AssetManager::Clear();
	CHECK(blue.expired());
}

TEST_CASE("Decals change normals, roughness and metallic, and glow")
{
	Stage stage;
	Entity wall = stage.Wall(glm::vec3(0.5f));
	stage.World.GetRendererSettings().AmbientColor = glm::vec3(0.0f);
	Entity sun = stage.World.CreateEntity("Sun");
	auto& light = sun.AddComponent<DirectionalLightComponent>();
	light.CastShadows = false;
	light.Intensity = 1.0f;
	// From the right, 60 degrees off the wall's normal.
	sun.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 60.0f, 0.0f)));
	const float plain = stage.At(stage.Draw(), glm::vec3(0.0f)).r;
	REQUIRE(plain > 0.01f);

	Entity entity = stage.Decal(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(1.0f));
	auto& decal = entity.GetComponent<DecalComponent>();
	decal.AlbedoStrength = decal.SurfaceStrength = 0.0f;
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r == doctest::Approx(plain).epsilon(0.001));
	// Turned right by 45 degrees, towards the light; then left.
	decal.NormalMap = stage.Picture("Right.png", 4, 4, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 218, 128, 218, 255 }; });
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r > plain * 1.6f);
	entity.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 0.0f, 180.0f)));
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r < plain * 0.3f);
	decal.NormalStrength = 0.0f;
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r == doctest::Approx(plain).epsilon(0.001));

	// Green is up, whichever way the picture is turned.
	decal.NormalStrength = 1.0f;
	decal.NormalMap = stage.Picture("Up.png", 4, 4, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 128, 218, 218, 255 }; });
	sun.GetTransform().SetRotationEuler(glm::radians(glm::vec3(-60.0f, 0.0f, 0.0f)));
	entity.GetTransform().SetRotationEuler(glm::vec3(0.0f));
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r > plain * 1.6f);
	entity.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 0.0f, 180.0f)));
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r < plain * 0.3f);
	sun.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 60.0f, 0.0f)));
	decal.NormalStrength = 0.0f;

	// A metal has no diffuse light: what is left is the wall as if it were that metal.
	decal.SurfaceStrength = 1.0f;
	decal.Metallic = 1.0f;
	decal.Roughness = 0.6f;
	const float decalMetal = stage.At(stage.Draw(), glm::vec3(0.0f)).r;
	decal.Enabled = false;
	auto& material = wall.GetComponent<MaterialComponent>();
	material.Metallic = 1.0f;
	material.Roughness = 0.6f;
	CHECK(decalMetal == doctest::Approx(stage.At(stage.Draw(), glm::vec3(0.0f)).r).epsilon(0.005));
	material.Metallic = 0.0f;
	material.Roughness = 1.0f;
	decal.Enabled = true;
	// The map multiplies them: green for roughness, blue for metallic.
	decal.MetallicRoughnessMap = stage.Picture("Dielectric.png", 4, 4, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 0, 255, 0, 255 }; });
	decal.Roughness = 1.0f;
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r == doctest::Approx(plain).epsilon(0.005));

	decal.SurfaceStrength = 0.0f;
	decal.EmissiveColor = { 1.0f, 0.5f, 0.0f };
	decal.EmissiveIntensity = 4.0f;
	decal.Opacity = 0.5f;
	CHECK(Near(stage.At(stage.Draw(), glm::vec3(0.0f)), glm::vec3(plain) + glm::vec3(2.0f, 1.0f, 0.0f), 0.02f));
	decal.EmissiveMap = stage.Picture("Dark.png", 4, 4, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 0, 0, 0, 255 }; });
	CHECK(stage.At(stage.Draw(), glm::vec3(0.0f)).r == doctest::Approx(plain).epsilon(0.001));
}

TEST_CASE("Maps that cannot be used change nothing")
{
	Stage stage;
	const glm::vec3 albedo(0.2f, 0.4f, 0.6f);
	stage.Wall(albedo);
	stage.World.GetRendererSettings().AmbientColor = glm::vec3(0.0f);
	Entity sun = stage.World.CreateEntity("Sun");
	sun.AddComponent<DirectionalLightComponent>().CastShadows = false;
	sun.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 60.0f, 0.0f)));
	Entity entity = stage.Decal(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(1.0f));
	auto& decal = entity.GetComponent<DecalComponent>();
	decal.AlbedoStrength = decal.SurfaceStrength = 0.0f;
	const Image plain = stage.Draw();
	// A Radiance picture, which loads but has no place among 8-bit maps.
	const std::string hdr = "Assets/Bright.hdr";
	stage.Project.WriteFile(hdr, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 4\n" + std::string(64, '\x80'));
	REQUIRE(AssetManager::GetTexture(hdr));
	REQUIRE(AssetManager::GetTexture(hdr)->Format == TextureFormat::RGBA32F);
	decal.NormalMap = hdr;
	CHECK(Same(stage.Draw(), plain));
	CHECK(Same(stage.Draw(), plain));
	decal.NormalMap.clear();
	decal.EmissiveColor = glm::vec3(1.0f);
	decal.EmissiveMap = hdr;
	CHECK(Same(stage.Draw(), plain));
	decal.EmissiveMap.clear();
	decal.EmissiveColor = glm::vec3(0.0f);
	decal.AlbedoStrength = 1.0f;
	decal.AlbedoMap = hdr;
	CHECK(Same(stage.Draw(), plain));
}

TEST_CASE("A mesh decides whether decals show on it")
{
	Stage stage;
	Entity wall = stage.Wall();
	stage.Decal(glm::vec3(0.0f), glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	auto& mesh = wall.GetComponent<MeshComponent>();
	const auto shows = [&] { return Near(stage.At(stage.Draw(), glm::vec3(0.0f)), { 1.0f, 0.0f, 0.0f }); };
	CHECK(shows());
	mesh.ReceiveDecals = DecalReceiver::Never;
	CHECK_FALSE(shows());
	mesh.ReceiveDecals = DecalReceiver::Auto;
	wall.AddComponent<AnimatorComponent>();
	CHECK_FALSE(shows());
	mesh.ReceiveDecals = DecalReceiver::Always;
	CHECK(shows());
	// Never on glass.
	stage.Project.WriteFile("Assets/Glass.bmaterial", R"({"Version":1,"AlphaMode":"Blend","AlbedoColor":[0.2,0.4,0.6,1]})");
	wall.GetComponent<MaterialComponent>().Material = "Assets/Glass.bmaterial";
	CHECK_FALSE(shows());
}

TEST_CASE("Custom shaders get decals after their own code, lit or not")
{
	Stage stage;
	Entity wall = stage.Wall();
	stage.Decal({ 0.5f, 0.0f, 0.0f }, glm::vec3(0.8f), { 1.0f, 0.0f, 0.0f });
	for (const std::string lighting : { "", "#pragma lighting unlit\n" })
	{
		CAPTURE(lighting);
		stage.Project.WriteFile("Assets/S.bshader", lighting + "void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n	surface.Albedo = vec3(0.0, 1.0, 0.0);\n}\n");
		stage.Project.WriteFile("Assets/M.bmaterial", R"({"Version":1,"Shader":"Assets/S.bshader","Roughness":1})");
		AssetManager::ReloadChanged({ "Assets/S.bshader", "Assets/M.bmaterial" });
		wall.GetComponent<MaterialComponent>().Material = "Assets/M.bmaterial";
		const Image image = stage.Draw();
		CHECK(Near(stage.At(image, { 0.5f, 0.0f, 0.0f }), { 1.0f, 0.0f, 0.0f }));
		CHECK(Near(stage.At(image, { -0.5f, 0.0f, 0.0f }), { 0.0f, 1.0f, 0.0f }));
	}
}

TEST_CASE("More decals than fit keep the ones on top, and a texture that cannot be made fails the frame once")
{
	Stage stage;
	stage.Wall();
	for (uint32_t i = 0; i < MaxSceneDecals + 3; i++)
		stage.Decal(glm::vec3(0.0f), glm::vec3(0.5f), { 0.0f, 0.0f, 1.0f });
	Entity top = stage.Decal(glm::vec3(0.0f), glm::vec3(0.5f), { 1.0f, 0.0f, 0.0f });
	top.GetComponent<DecalComponent>().Priority = 1;
	CHECK(Near(stage.At(stage.Draw(), glm::vec3(0.0f)), { 1.0f, 0.0f, 0.0f }));
	CHECK(stage.Renderer->GetStatistics().Decals == MaxSceneDecals);
	CHECK(stage.Renderer->GetStatistics().DecalsSkipped == 4);

	top.GetComponent<DecalComponent>().AlbedoMap = stage.Picture("Green.png", 8, 8, [](uint32_t, uint32_t) { return std::array<uint8_t, 4>{ 0, 255, 0, 255 }; });
	top.GetComponent<DecalComponent>().AlbedoColor = glm::vec3(1.0f);
	stage.Device->FailTexture("DecalColors");
	stage.Draw(true);
	stage.Draw(true);
	CHECK(stage.Device->GetFailureCount() == 1);
	stage.Device->FailTexture("");
	// Tried again once the set of pictures changes.
	top.GetComponent<DecalComponent>().AlbedoMap.clear();
	stage.Draw();
	top.GetComponent<DecalComponent>().AlbedoMap = "Assets/Green.png";
	CHECK(Near(stage.At(stage.Draw(), glm::vec3(0.0f)), { 0.0f, 1.0f, 0.0f }));
}
