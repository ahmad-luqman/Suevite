#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "GPUFixture.h"

#include "../Source/TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/ImageUtils.h>
#include <Suevite/Core/JobSystem.h>
#include <Suevite/Project/Project.h>
#include <Suevite/Renderer/SceneRenderer.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cstdlib>
#include <string>
#include <vector>

using namespace Suevite;

namespace {

	constexpr uint32_t Size = 128;

	struct Rgb
	{
		int R = 0, G = 0, B = 0;
	};

	std::ostream& operator<<(std::ostream& stream, const Rgb& c)
	{
		return stream << "(" << c.R << ", " << c.G << ", " << c.B << ")";
	}

	bool Near(const Rgb& a, const Rgb& b, int tolerance = 3)
	{
		return std::abs(a.R - b.R) <= tolerance && std::abs(a.G - b.G) <= tolerance && std::abs(a.B - b.B) <= tolerance;
	}

	// A project, a renderer, and a camera at (0, 0, 5) looking at a quad-like cube that fills the middle of the picture.
	struct Stage
	{
		SueviteTest::TempProject Project{ "SurfaceShaderGPU" };
		Scope<GraphicsDevice> Graphics = CreateTestGraphics();
		Scope<SceneRenderer> Renderer;
		Scene World;
		Entity Cube;

		explicit Stage(const SceneRendererSpecification& specification = {})
		{
			AssetManager::Clear();
			Renderer = CreateScope<SceneRenderer>(Graphics->GetDevice(), specification);
			REQUIRE(Renderer->Initialize());
			Renderer->SetViewportSize(Size, Size);
			Cube = World.CreateEntity("Cube");
			Cube.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
			Cube.GetTransform().Scale = { 3.0f, 3.0f, 0.5f };
			Cube.AddComponent<MaterialComponent>().Material = "Assets/M.bmaterial";
			// Colors as they are: no curve, exposure 1.
			auto& post = World.CreateEntity("Post").AddComponent<PostProcessComponent>();
			post.Tonemap = Tonemapper::None;
			post.BloomEnabled = false;
			post.AutoExposure = false;
			post.FXAAEnabled = false;
			post.TAAEnabled = false;
			post.SSAOEnabled = false;
		}
		~Stage()
		{
			CHECK(Graphics->GetValidationErrorCount() == 0);
			Renderer.reset();
			AssetManager::Clear();
		}

		void Shader(const std::string& body, const std::string& declarations = {})
		{
			Project.WriteFile("Assets/S.bshader", declarations + "void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n" + body + "\n}\n");
			AssetManager::ReloadChanged({ "Assets/S.bshader" });
		}
		void Material(const std::string& fields = {})
		{
			Project.WriteFile("Assets/M.bmaterial", R"({"Version":1,"Shader":"Assets/S.bshader")" + (fields.empty() ? "" : "," + fields) + "}");
			AssetManager::ReloadChanged({ "Assets/M.bmaterial" });
		}

		std::vector<uint8_t> Pixels()
		{
			RenderCamera camera;
			camera.Position = { 0.0f, 0.0f, 5.0f };
			camera.View = glm::lookAt(camera.Position, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			camera.Near = 0.1f;
			camera.Far = 50.0f;
			camera.Projection = glm::perspective(glm::radians(45.0f), 1.0f, camera.Near, camera.Far);
			Renderer->Render(World, camera, 1.0f / 60.0f);
			REQUIRE_FALSE(Renderer->GetStatistics().Failed);
			std::vector<uint8_t> pixels;
			uint32_t width = 0, height = 0;
			REQUIRE(Renderer->ReadOutputPixels(pixels, width, height));
			return pixels;
		}
		static Rgb At(const std::vector<uint8_t>& pixels, uint32_t x, uint32_t y)
		{
			const size_t offset = (size_t{ y } * Size + x) * 4;
			return { pixels[offset], pixels[offset + 1], pixels[offset + 2] };
		}
		Rgb Middle() { return At(Pixels(), Size / 2, Size / 2); }
	};

	const std::string s_Unlit = "#pragma lighting unlit\n";
	const Rgb s_Red{ 255, 0, 0 }, s_Green{ 0, 255, 0 }, s_Blue{ 0, 0, 255 }, s_White{ 255, 255, 255 }, s_Magenta{ 255, 0, 255 };

}

TEST_CASE("A surface shader's code, defaults, material values and entity values reach the picture")
{
	Stage stage;
	stage.Shader("surface.Albedo = params.Tint.rgb * params.Scale; if (params.Flip) surface.Albedo = surface.Albedo.bgr; surface.Emissive = vec3(0, 0, params.Steps == 2 ? 1 : 0) + vec3(params.Offset, 0);",
				 s_Unlit + "#pragma param color Tint 1 0 0 1\n#pragma param float Scale 1\n#pragma param bool Flip\n#pragma param int Steps\n#pragma param vec2 Offset\n");
	stage.Material();
	CHECK(Near(stage.Middle(), s_Red));
	stage.Material(R"("Parameters":{"Tint":[0,1,0,1]})");
	CHECK(Near(stage.Middle(), s_Green));
	stage.Material(R"("Parameters":{"Flip":true})");
	CHECK(Near(stage.Middle(), s_Blue));
	stage.Material(R"("Parameters":{"Scale":0,"Steps":2,"Offset":[1,1]})");
	CHECK(Near(stage.Middle(), s_White));
	// The wrong type leaves the default.
	stage.Material(R"("Parameters":{"Scale":[0,0],"Tint":1})");
	CHECK(Near(stage.Middle(), s_Red));

	// An entity's own values, without touching its neighbour's, which share a binding set and pipeline.
	Entity right = stage.World.CreateEntity("Right");
	right.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
	right.GetTransform().Translation = { 0.9f, 0.0f, 1.0f };
	right.AddComponent<MaterialComponent>().Material = "Assets/M.bmaterial";
	right.GetComponent<MaterialComponent>().Parameters = { { "Tint", { 0, 0, 1, 1 } }, { "Unknown", glm::vec4(1) } };
	const auto pixels = stage.Pixels();
	CHECK(Near(Stage::At(pixels, Size / 2, Size / 2), s_Red));
	CHECK(Near(Stage::At(pixels, Size / 2 + 34, Size / 2), s_Blue));
	CHECK(stage.Renderer->GetStatistics().DrawCalls == 1);
	CHECK(stage.Renderer->GetStatistics().Materials == 2);
}

TEST_CASE("Surface shader textures use their defaults, the material's images and their color space")
{
	Stage stage;
	std::string error;
	const std::vector<uint8_t> gray = { 128, 128, 128, 255 };
	REQUIRE_MESSAGE(WritePng(Project::ResolvePath("Assets/Gray.png"), gray, 1, 1, error), error);
	const std::string declarations = s_Unlit + "#pragma param texture White\n#pragma param texture Black black\n#pragma param texture Mid gray\n#pragma param texture Flat normal\n#pragma param texture Data\n#pragma param color_texture Paint\n";
	stage.Material();
	const auto shows = [&](const std::string& value) {
		stage.Shader("surface.Albedo = " + value + ";", declarations);
		return stage.Middle();
	};
	CHECK(Near(shows("texture(White, fragment.UV).rgb"), s_White));
	CHECK(Near(shows("texture(Black, fragment.UV).rgb"), { 0, 0, 0 }));
	// Output is sRGB encoded: 0.5 shows as 188.
	CHECK(Near(shows("texture(Mid, fragment.UV).rgb"), { 188, 188, 188 }));
	CHECK(Near(shows("texture(Flat, fragment.UV).rgb"), { 188, 188, 255 }));
	stage.Material(R"("Parameters":{"Data":"Assets/Gray.png","Paint":"Assets/Gray.png"})");
	CHECK(Near(shows("texture(Data, fragment.UV).rgb"), { 188, 188, 188 }));
	CHECK(Near(shows("texture(Paint, fragment.UV).rgb"), { 128, 128, 128 }));
	// A missing image leaves the default.
	stage.Material(R"("Parameters":{"Mid":"Assets/None.png"})");
	CHECK(Near(shows("texture(Mid, fragment.UV).rgb"), { 188, 188, 188 }));
}

TEST_CASE("Surface shaders get the documented inputs")
{
	Stage stage;
	stage.Material();
	const auto shows = [&](const std::string& condition) {
		stage.Shader("surface.Albedo = (" + condition + ") ? vec3(0, 1, 0) : vec3(1, 0, 0);", s_Unlit);
		return Near(stage.Middle(), s_Green);
	};
	CHECK(shows("distance(fragment.WorldPosition, vec3(0, 0, 0.25)) < 0.1"));
	CHECK(shows("distance(fragment.WorldNormal, vec3(0, 0, 1)) < 0.01"));
	CHECK(shows("distance(fragment.ViewDirection, vec3(0, 0, 1)) < 0.05"));
	CHECK(shows("distance(fragment.UV, vec2(0.5)) < 0.05 && distance(fragment.UV1, vec2(0.5)) < 0.05"));
	CHECK(shows("distance(fragment.ScreenUV, vec2(0.5)) < 0.02"));
	CHECK(shows("fragment.FrontFacing && abs(length(fragment.WorldTangent.xyz) - 1.0) < 0.01"));
	CHECK(shows("fragment.Time == 0.0"));
	// A flat normal map changes nothing; one that leans along +U turns the normal towards +X.
	CHECK(shows("distance(ApplyNormalMap(fragment, vec3(0.5, 0.5, 1.0), 1.0), fragment.WorldNormal) < 0.02"));
	CHECK(shows("ApplyNormalMap(fragment, vec3(1.0, 0.5, 0.5), 1.0).x > 0.99"));
	// surface starts as what the material says.
	stage.Material(R"("AlbedoColor":[0,0,1,1],"Metallic":0.25,"Roughness":0.75)");
	CHECK(shows("surface.Albedo == vec3(0, 0, 1) && abs(surface.Metallic - 0.25) < 0.01 && abs(surface.Roughness - 0.75) < 0.01 && surface.Alpha == 1.0"));
}

TEST_CASE("Lit surface shaders are lit as built-in materials, custom ones by their LightMain")
{
	Stage stage;
	Entity sun = stage.World.CreateEntity("Sun");
	sun.AddComponent<DirectionalLightComponent>().CastShadows = false;
	// Code that changes nothing gives the same picture to the bit.
	stage.Shader("");
	stage.Material(R"("AlbedoColor":[0.8,0.4,0.2,1],"Clearcoat":0.5)");
	const auto custom = stage.Pixels();
	stage.Project.WriteFile("Assets/M.bmaterial", R"({"Version":1,"AlbedoColor":[0.8,0.4,0.2,1],"Clearcoat":0.5})");
	AssetManager::ReloadChanged({ "Assets/M.bmaterial" });
	CHECK(custom == stage.Pixels());

	// Light along -Z at the cube's +Z face; the floor of a dark environment adds nothing red.
	stage.Project.WriteFile("Assets/S.bshader", "#pragma lighting custom\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface) { surface.Albedo = vec3(0); surface.Occlusion = 0.0; surface.Roughness = 1.0; }\n"
												"vec3 LightMain(SurfaceInput fragment, Surface surface, LightInput light) { return dot(surface.Normal, light.Direction) > 0.99 && light.Radiance.r > 0.0 ? vec3(1, 0, 0) : vec3(0, 1, 0); }\n");
	AssetManager::ReloadChanged({ "Assets/S.bshader" });
	stage.Material();
	const Rgb lit = stage.Middle();
	CAPTURE(lit);
	CHECK(lit.R == 255);
	CHECK(lit.G < 128);
}

TEST_CASE("Surface code shapes alpha tests, blending and shadows")
{
	Stage stage;
	stage.Shader("surface.Albedo = vec3(1, 0, 0); surface.Alpha = fragment.WorldPosition.x < 0.0 ? 1.0 : 0.0;", s_Unlit);
	const auto halves = [&] {
		const auto pixels = stage.Pixels();
		return std::pair(Stage::At(pixels, Size / 2 - 20, Size / 2), Stage::At(pixels, Size / 2 + 20, Size / 2));
	};
	// By position: the far side's UVs are mirrored. Opaque: alpha is ignored.
	stage.Material();
	CHECK(Near(halves().first, s_Red));
	CHECK(Near(halves().second, s_Red));
	for (const char* mode : { "Mask", "Blend" })
	{
		INFO(mode);
		stage.Material(std::string(R"("DoubleSided":true,"AlphaMode":")") + mode + "\"");
		CHECK(Near(halves().first, s_Red));
		CHECK_FALSE(Near(halves().second, s_Red, 40));
	}

	// The masked half also casts no shadow, from the sun and from a spot light.
	Entity wall = stage.World.CreateEntity("Wall");
	wall.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
	wall.GetTransform().Translation = { 0.0f, 0.0f, -2.0f };
	wall.GetTransform().Scale = { 12.0f, 12.0f, 0.5f };
	wall.AddComponent<MaterialComponent>().AlbedoColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
	stage.Material(R"("DoubleSided":true,"AlphaMode":"Mask")");
	for (const bool spot : { false, true })
	{
		INFO("spot ", spot);
		// Lit from above, so the shadow falls below the cube.
		Entity light = stage.World.CreateEntity("Light");
		light.GetTransform().Translation = { 0.0f, 5.0f, 5.0f };
		light.GetTransform().SetRotationEuler({ -glm::radians(40.0f), 0.0f, 0.0f });
		if (spot)
		{
			auto& component = light.AddComponent<SpotLightComponent>();
			component.CastShadows = true;
			component.Range = 40.0f;
			component.Intensity = 200.0f;
			component.OuterConeAngle = 40.0f;
			component.InnerConeAngle = 35.0f;
		}
		else
			light.AddComponent<DirectionalLightComponent>().CastShadows = true;
		const auto pixels = stage.Pixels();
		const Rgb shadow = Stage::At(pixels, Size / 2 - 20, Size - 8), open = Stage::At(pixels, Size / 2 + 20, Size - 8);
		CAPTURE(shadow);
		CAPTURE(open);
		CHECK(open.R > shadow.R + 30);
		stage.World.DestroyEntity(light);
	}
}

TEST_CASE("A shader that does not compile shows, and a fixed one replaces it")
{
	Stage stage;
	stage.Shader("surface.Albedo = nope;", s_Unlit);
	stage.Material(R"("AlbedoColor":[0,1,0,1])");
	const Rgb broken = stage.Middle();
	CAPTURE(broken);
	CHECK(broken.R > 240);
	CHECK(broken.B > 240);
	CHECK(broken.G < 60);
	stage.Shader("surface.Albedo = vec3(0, 0, 1);", s_Unlit);
	CHECK(Near(stage.Middle(), s_Blue));
}

TEST_CASE("Surface shaders draw in every prepass variant, and picking reads them")
{
	Stage stage({ .Picking = true });
	stage.Shader("surface.Albedo = vec3(1, 0, 0); surface.Alpha = fragment.WorldPosition.x < 0.0 ? 1.0 : 0.0;", s_Unlit);
	auto& post = stage.World.FindEntityByName("Post").GetComponent<PostProcessComponent>();
	for (const char* mode : { "Opaque", "Mask", "Blend" })
		for (const bool taa : { false, true })
		{
			INFO(mode, " taa ", taa);
			post.TAAEnabled = taa;
			stage.Material(std::string(R"("DoubleSided":true,"AlphaMode":")") + mode + "\"");
			for (int frame = 0; frame < 3; frame++)
				stage.Pixels();
			CHECK(Near(Stage::At(stage.Pixels(), Size / 2 - 20, Size / 2), s_Red, 12));
			CHECK(stage.Renderer->Pick(Size / 2 - 20, Size / 2) == stage.Cube.GetUUID());
			if (std::string(mode) == "Mask")
				CHECK_FALSE(stage.Renderer->Pick(Size / 2 + 20, Size / 2).value_or(UUID(0)).IsValid());
		}
}

TEST_CASE("A streaming renderer draws the plain material until the shader is compiled")
{
	Stage stage({ .AsyncLoading = true });
	stage.Shader("surface.Albedo = vec3(1, 0, 0);", s_Unlit);
	stage.Material(R"("AlbedoColor":[0,1,0,1])");
	Rgb color;
	for (int frame = 0; frame < 600 && !Near(color, s_Red); frame++)
	{
		color = stage.Middle();
		CHECK_FALSE(Near(color, s_Magenta, 60));
		AssetManager::WaitForLoads();
	}
	CHECK(Near(color, s_Red));
}
