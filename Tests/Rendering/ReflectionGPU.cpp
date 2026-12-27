#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "FailingDevice.h"
#include "GPUFixture.h"

#include "../Source/TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/IrradianceProbes.h>
#include <Suevite/Asset/ReflectionCubemap.h>
#include <Suevite/Project/Project.h>
#include <Suevite/Renderer/ProbeBaker.h>
#include <Suevite/Renderer/ReflectionProbes.h>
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
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace Suevite;

namespace {

	constexpr uint32_t Size = 128;
	using Image = std::vector<glm::vec4>;
	constexpr float BoxHalf = 0.5f;

	// Where a direction is in a cubemap, as Vulkan's table of faces has it (not taken from the engine).
	struct CubePlace
	{
		uint32_t Face;
		glm::vec2 UV;
	};
	CubePlace FindInCube(const glm::vec3& d)
	{
		const glm::vec3 a = glm::abs(d);
		if (a.x >= a.y && a.x >= a.z)
			return { d.x > 0.0f ? 0u : 1u, glm::vec2(d.x > 0.0f ? -d.z : d.z, -d.y) / a.x * 0.5f + 0.5f };
		if (a.y >= a.z)
			return { d.y > 0.0f ? 2u : 3u, glm::vec2(d.x, d.y > 0.0f ? d.z : -d.z) / a.y * 0.5f + 0.5f };
		return { d.z > 0.0f ? 4u : 5u, glm::vec2(d.z > 0.0f ? d.x : -d.x, -d.y) / a.z * 0.5f + 0.5f };
	}
	glm::vec3 TexelDirection(uint32_t face, float u, float v)
	{
		const float s = u * 2.0f - 1.0f, t = v * 2.0f - 1.0f;
		const std::array<glm::vec3, 6> directions = { glm::vec3(1.0f, -t, -s), glm::vec3(-1.0f, -t, s), glm::vec3(s, 1.0f, t), glm::vec3(s, -1.0f, -t), glm::vec3(s, -t, 1.0f), glm::vec3(-s, -t, -1.0f) };
		return glm::normalize(directions[face]);
	}
	glm::vec3 Look(const ReflectionCubemap& cubemap, const glm::vec3& direction, uint32_t mip = 0)
	{
		const CubePlace place = FindInCube(direction);
		const uint32_t size = ReflectionCubemap::GetMipSize(mip);
		const auto texel = glm::min(glm::uvec2(place.UV * static_cast<float>(size)), glm::uvec2(size - 1));
		return ReflectionCubemap::UnpackTexel(cubemap.Texels[ReflectionCubemap::GetOffset(mip, place.Face) + size_t{ texel.y } * size + texel.x]);
	}

	Ref<const ReflectionCubemap> MakeCubemap(const std::function<glm::vec3(const glm::vec3& direction, uint32_t mip)>& light, const glm::vec3& position = glm::vec3(0.0f))
	{
		ReflectionCubemap cubemap;
		cubemap.Position = position;
		for (uint32_t mip = 0; mip < ReflectionCubemap::MipCount; mip++)
			for (uint32_t face = 0; face < ReflectionCubemap::FaceCount; face++)
				for (uint32_t y = 0; y < ReflectionCubemap::GetMipSize(mip); y++)
					for (uint32_t x = 0; x < ReflectionCubemap::GetMipSize(mip); x++)
					{
						const float size = static_cast<float>(ReflectionCubemap::GetMipSize(mip));
						const glm::vec3 color = light(TexelDirection(face, (static_cast<float>(x) + 0.5f) / size, (static_cast<float>(y) + 0.5f) / size), mip);
						cubemap.Texels.push_back(ReflectionCubemap::PackTexel(glm::packHalf1x16(color.r), glm::packHalf1x16(color.g), glm::packHalf1x16(color.b)));
					}
		return CreateRef<const ReflectionCubemap>(std::move(cubemap));
	}
	Ref<const ReflectionCubemap> MakeUniform(const glm::vec3& light)
	{
		return MakeCubemap([&](const glm::vec3&, uint32_t) { return light; });
	}

	// Only what a test adds gives light.
	struct Stage
	{
		SueviteTest::TempProject Project{ "ReflectionGPU" };
		Scope<GraphicsDevice> Graphics = CreateTestGraphics();
		nvrhi::RefCountPtr<Tests::FailingDevice> Device = nvrhi::RefCountPtr<Tests::FailingDevice>::Create(new Tests::FailingDevice(Graphics->GetDevice()));
		Scope<SceneRenderer> Renderer = CreateScope<SceneRenderer>(Device);
		Ref<Scene> World = CreateRef<Scene>();
		Entity Sky;
		RenderCamera Camera;
		std::map<UUID, Ref<const ReflectionCubemap>> Baked;

		Stage()
		{
			AssetManager::Clear();
			REQUIRE(Renderer->Initialize());
			Renderer->SetViewportSize(Size, Size);
			Renderer->SetReflectionResolver([this](UUID entity, const ReflectionProbeComponent&) { return Baked[entity]; });
			Sky = World->CreateEntity("Sky");
			auto& sky = Sky.AddComponent<SkyLightComponent>();
			sky.Intensity = 0.0f;
			sky.ShowBackground = false;
			World->GetRendererSettings().AmbientColor = glm::vec3(0.0f);
			World->GetRendererSettings().SSAOEnabled = false;
			LookFrom({ 0.6f, 1.6f, 4.0f }, { 0.0f, 0.2f, 0.0f });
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
			Camera.Projection = glm::perspective(glm::radians(60.0f), 1.0f, Camera.Near, Camera.Far);
		}
		Entity Box(const glm::vec3& position, const glm::vec3& scale, const glm::vec3& emission)
		{
			Entity box = World->CreateEntity("Box");
			box.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
			box.GetTransform().Translation = position;
			box.GetTransform().Scale = scale;
			auto& material = box.AddComponent<MaterialComponent>();
			material.AlbedoColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			material.EmissiveColor = emission;
			material.EmissiveIntensity = 1.0f;
			material.Roughness = 1.0f;
			material.Metallic = 0.0f;
			return box;
		}
		// Its top is at height 0.
		Entity Mirror(float roughness)
		{
			Entity floor = Box({ 0.0f, -0.5f, 0.0f }, { 12.0f, 1.0f, 12.0f }, glm::vec3(0.0f));
			auto& material = floor.GetComponent<MaterialComponent>();
			material.AlbedoColor = glm::vec4(1.0f);
			material.Metallic = 1.0f;
			material.Roughness = roughness;
			return floor;
		}
		Entity Probe(const glm::vec3& position, const glm::vec3& size, Ref<const ReflectionCubemap> cubemap)
		{
			Entity entity = World->CreateEntity("Probe");
			entity.GetTransform().Translation = position;
			auto& probe = entity.AddComponent<ReflectionProbeComponent>();
			probe.Size = size;
			probe.BlendDistance = 0.0f;
			Baked[entity.GetUUID()] = std::move(cubemap);
			return entity;
		}
		PostProcessComponent& Post()
		{
			for (const entt::entity handle : World->GetAllEntitiesWith<PostProcessComponent>())
				return Entity(handle, World.get()).GetComponent<PostProcessComponent>();
			auto& post = World->CreateEntity("Post").AddComponent<PostProcessComponent>();
			post.SSREnabled = true;
			return post;
		}
		// The linear picture before tonemapping, its rendered part.
		Image Draw()
		{
			Renderer->Render(*World, Camera, 1.0f / 60.0f);
			REQUIRE_FALSE(Renderer->GetStatistics().Failed);
			const uint32_t width = Renderer->GetRenderWidth(), height = Renderer->GetRenderHeight();
			nvrhi::TextureDesc desc;
			desc.width = width;
			desc.height = height;
			desc.format = nvrhi::Format::RGBA16_FLOAT;
			const auto staging = Device->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
			const auto commands = Device->createCommandList({});
			nvrhi::TextureSlice slice;
			slice.width = width;
			slice.height = height;
			slice.depth = 1;
			commands->open();
			commands->copyTexture(staging, nvrhi::TextureSlice(), Renderer->GetSceneColorTexture(), slice);
			commands->close();
			Device->executeCommandList(commands);
			REQUIRE(Device->waitForIdle());
			size_t pitch = 0;
			const auto* data = static_cast<const uint8_t*>(Device->mapStagingTexture(staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &pitch));
			REQUIRE(data);
			Image image(size_t{ width } * height);
			for (size_t i = 0; i < image.size(); i++)
			{
				std::array<uint16_t, 4> texel{};
				std::memcpy(texel.data(), data + i / width * pitch + i % width * sizeof(texel), sizeof(texel));
				image[i] = { glm::unpackHalf1x16(texel[0]), glm::unpackHalf1x16(texel[1]), glm::unpackHalf1x16(texel[2]), glm::unpackHalf1x16(texel[3]) };
			}
			Device->unmapStagingTexture(staging);
			return image;
		}
		struct Ray
		{
			glm::vec3 Origin, Direction;
		};
		Ray GetRay(float x, float y) const
		{
			const glm::mat4 inverse = glm::inverse(Camera.Projection * Camera.View);
			const glm::vec2 ndc(x / static_cast<float>(Renderer->GetRenderWidth()) * 2.0f - 1.0f, 1.0f - y / static_cast<float>(Renderer->GetRenderHeight()) * 2.0f);
			const glm::vec4 near = inverse * glm::vec4(ndc, 0.0f, 1.0f), far = inverse * glm::vec4(ndc, 1.0f, 1.0f);
			const glm::vec3 origin = glm::vec3(near) / near.w;
			return { origin, glm::normalize(glm::vec3(far) / far.w - origin) };
		}
	};

	bool Same(const Image& a, const Image& b)
	{
		return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::vec4)) == 0;
	}

	// The distance to a cube of side 1 around `center`, and which side it is.
	std::optional<std::pair<float, glm::vec3>> HitBox(const Stage::Ray& ray, const glm::vec3& center, float half = BoxHalf)
	{
		const glm::vec3 a = (center - half - ray.Origin) / ray.Direction, b = (center + half - ray.Origin) / ray.Direction;
		const glm::vec3 enter = glm::min(a, b), leave = glm::max(a, b);
		const float first = std::max({ enter.x, enter.y, enter.z });
		if (first > std::min({ leave.x, leave.y, leave.z }) || first <= 0.0f)
			return std::nullopt;
		glm::vec3 normal(0.0f);
		const glm::length_t axis = first == enter.x ? 0 : (first == enter.y ? 1 : 2);
		normal[axis] = ray.Direction[axis] > 0.0f ? -1.0f : 1.0f;
		return std::pair(first, normal);
	}

	enum class Mirrored
	{
		None,    // The pixel is not the floor, or too close to an edge to say.
		Nothing, // The mirrored ray leaves without meeting the box.
		Seen,    // It meets a side of the box that the camera sees.
		Hidden,  // It meets another side.
	};
	Mirrored Classify(const Stage& stage, uint32_t x, uint32_t y, const glm::vec3& box)
	{
		std::optional<Mirrored> all;
		// The pixel and what is around it must agree.
		for (const glm::vec2& offset : { glm::vec2(0.0f), glm::vec2(-2.0f), glm::vec2(2.0f), glm::vec2(-2.0f, 2.0f), glm::vec2(2.0f, -2.0f) })
		{
			const Stage::Ray ray = stage.GetRay(static_cast<float>(x) + 0.5f + offset.x, static_cast<float>(y) + 0.5f + offset.y);
			if (ray.Direction.y >= 0.0f || HitBox(ray, box))
				return Mirrored::None;
			const glm::vec3 point = ray.Origin - ray.Direction * (ray.Origin.y / ray.Direction.y);
			if (std::max(std::abs(point.x), std::abs(point.z)) > 5.5f)
				return Mirrored::None;
			const Stage::Ray mirrored{ point, ray.Direction * glm::vec3(1.0f, -1.0f, 1.0f) };
			Mirrored kind = Mirrored::Nothing;
			if (const auto hit = HitBox(mirrored, box))
			{
				const glm::vec3 there = point + mirrored.Direction * hit->first;
				kind = glm::dot(hit->second, ray.Direction) < -0.15f && glm::dot(hit->second, there - ray.Origin) < 0.0f ? Mirrored::Seen : Mirrored::Hidden;
			}
			if (all && *all != kind)
				return Mirrored::None;
			all = kind;
		}
		return all.value_or(Mirrored::None);
	}

	struct Comparison
	{
		uint32_t Seen = 0, SeenRight = 0, Nothing = 0, NothingRight = 0;
	};
	// Where the floor should show the box and where what the probe has, and where it does.
	Comparison Compare(const Stage& stage, const Image& image, const glm::vec3& box, const std::function<bool(const glm::vec4&)>& isBox, const std::function<bool(const glm::vec4&)>& isProbe)
	{
		Comparison result;
		const uint32_t width = stage.Renderer->GetRenderWidth();
		for (uint32_t y = 2; y + 2 < stage.Renderer->GetRenderHeight(); y++)
			for (uint32_t x = 2; x + 2 < width; x++)
			{
				const glm::vec4& pixel = image[size_t{ y } * width + x];
				switch (Classify(stage, x, y, box))
				{
					case Mirrored::Seen:
						result.Seen++;
						result.SeenRight += isBox(pixel) ? 1 : 0;
						break;
					case Mirrored::Nothing:
						result.Nothing++;
						result.NothingRight += isProbe(pixel) ? 1 : 0;
						break;
					default:
						break;
				}
			}
		return result;
	}

	const glm::vec3 s_BoxPosition(0.0f, 0.5f, 0.0f);
	bool IsRed(const glm::vec4& pixel)
	{
		return pixel.r > 0.75f && pixel.r < 1.05f && pixel.g < 0.05f;
	}
	bool IsGreen(const glm::vec4& pixel)
	{
		return pixel.g > 0.75f && pixel.g < 1.05f && pixel.r < 0.05f;
	}

}

TEST_CASE("The shader reflects what the CPU's version of the formulas says")
{
	Stage stage;
	Entity floor = stage.Mirror(0.3f);
	const auto pattern = [](const glm::vec3& direction, float level) { return (glm::vec3(0.6f) + direction * 0.4f) * (1.0f + level * 0.5f); };
	const auto cubemap = [&](const glm::vec3& position) { return MakeCubemap([&](const glm::vec3& direction, uint32_t mip) { return pattern(direction, static_cast<float>(mip)); }, position); };
	Entity first = stage.Probe({ 0.4f, 0.8f, 0.3f }, { 4.0f, 2.5f, 5.0f }, cubemap({ 0.5f, -0.3f, 0.4f }));
	first.GetTransform().SetRotationEuler(glm::radians(glm::vec3(5.0f, 30.0f, 10.0f)));
	first.GetTransform().Scale = { 1.2f, 1.0f, 0.8f };
	first.GetComponent<ReflectionProbeComponent>().Priority = 1;
	first.GetComponent<ReflectionProbeComponent>().Intensity = 1.5f;
	first.GetComponent<ReflectionProbeComponent>().BlendDistance = 1.0f;
	stage.Probe({ -1.0f, 1.0f, 0.0f }, { 14.0f, 4.0f, 14.0f }, cubemap({ -1.0f, 0.5f, 0.0f }));
	Entity uniform = stage.Probe(glm::vec3(0.0f), glm::vec3(30.0f), MakeUniform(glm::vec3(1.0f)));
	uniform.GetComponent<ReflectionProbeComponent>().Priority = 9;
	for (const float roughness : { 0.1f, 0.45f, 0.9f })
	{
		CAPTURE(roughness);
		floor.GetComponent<MaterialComponent>().Roughness = roughness;
		// What a pixel reflects of light 1.
		uniform.GetComponent<ReflectionProbeComponent>().Enabled = true;
		const Image reflected = stage.Draw();
		CHECK(stage.Renderer->GetStatistics().ReflectionProbes == 3);
		uniform.GetComponent<ReflectionProbeComponent>().Enabled = false;
		const Image image = stage.Draw();
		CHECK(stage.Renderer->GetStatistics().ReflectionProbes == 2);
		const auto probes = CollectReflectionProbes(*stage.World, [&](UUID entity, const ReflectionProbeComponent&) { return stage.Baked[entity]; });
		REQUIRE(probes.size() == 2);
		float largest = 0.0f;
		uint32_t compared = 0, mixed = 0;
		for (uint32_t y = 2; y < Size; y += 5)
			for (uint32_t x = 2; x < Size; x += 5)
			{
				const Stage::Ray ray = stage.GetRay(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
				const glm::vec3 point = ray.Origin - ray.Direction * (ray.Origin.y / ray.Direction.y);
				if (ray.Direction.y >= -0.05f || std::max(std::abs(point.x), std::abs(point.z)) > 5.5f)
					continue;
				glm::vec3 light(0.0f);
				const auto lookups = LookUpReflection(probes, point, glm::reflect(ray.Direction, glm::vec3(0.0f, 1.0f, 0.0f)), roughness);
				for (const ReflectionLookup& lookup : lookups)
					light += pattern(lookup.Direction, lookup.Level) * probes[lookup.Probe].Intensity * lookup.Share;
				const glm::vec4& unit = reflected[size_t{ y } * Size + x];
				REQUIRE(unit.r > 0.3f);
				for (glm::length_t channel = 0; channel < 3; channel++)
					largest = std::max(largest, std::abs(image[size_t{ y } * Size + x][channel] / unit[channel] / light[channel] - 1.0f));
				compared++;
				mixed += lookups.size() > 1 ? 1 : 0;
			}
		INFO("compared ", compared, ", mixed ", mixed, ", largest difference ", largest);
		CHECK(compared > 150);
		CHECK(mixed > 10);
		// The files have 5 or 6 bits of fraction, and the coarsest levels 8 texels a side.
		CHECK(largest < 0.05f);
	}
}

TEST_CASE("A bake pictures each direction the right way around, in the probe's own space")
{
	Stage stage;
	// Nothing about these is symmetric: a face that is turned or mirrored puts them elsewhere.
	struct Marker
	{
		glm::vec3 Direction, Color;
	};
	const std::array<Marker, 6> markers = { {
		{ { 1.0f, 0.35f, 0.55f }, { 1.0f, 0.0f, 0.0f } },
		{ { -1.0f, 0.35f, 0.55f }, { 0.0f, 1.0f, 0.0f } },
		{ { 0.35f, 1.0f, 0.55f }, { 0.0f, 0.0f, 1.0f } },
		{ { 0.35f, -1.0f, 0.55f }, { 1.0f, 1.0f, 0.0f } },
		{ { 0.35f, 0.55f, 1.0f }, { 0.0f, 1.0f, 1.0f } },
		{ { 0.35f, 0.55f, -1.0f }, { 1.0f, 0.0f, 1.0f } },
	} };
	Entity probe = stage.Probe({ 3.0f, 1.0f, -2.0f }, glm::vec3(20.0f), nullptr);
	probe.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 40.0f, 0.0f)));
	probe.GetTransform().Scale = glm::vec3(2.0f);
	probe.GetComponent<ReflectionProbeComponent>().Offset = { 0.5f, 0.25f, -0.5f };
	const glm::mat4 frame = glm::translate(glm::mat4(1.0f), { 3.0f, 1.0f, -2.0f }) * glm::rotate(glm::mat4(1.0f), glm::radians(40.0f), { 0.0f, 1.0f, 0.0f });
	const glm::vec3 position(1.0f, 0.5f, -1.0f);
	for (const Marker& marker : markers)
		stage.Box(glm::vec3(frame * glm::vec4(position + marker.Direction * 5.0f, 1.0f)), glm::vec3(0.8f), marker.Color);
	std::string error;
	const auto baked = BakeLighting(stage.Device, stage.World, {}, error);
	REQUIRE_MESSAGE(baked, error);
	CHECK(baked->Volumes.empty());
	REQUIRE(baked->Reflections.size() == 1);
	CHECK(baked->Reflections[0].Entity == probe.GetUUID());
	const ReflectionCubemap& cubemap = *baked->Reflections[0].Cubemap;
	CHECK(glm::distance(cubemap.Position, position) < 1e-5f);
	CHECK(cubemap.InsideShare < 0.01f);
	for (const Marker& marker : markers)
	{
		CAPTURE(FindInCube(marker.Direction).Face);
		CHECK(glm::distance(Look(cubemap, marker.Direction), marker.Color) < 0.05f);
		// Everywhere else on the face is dark, its mirror images included.
		uint32_t bright = 0;
		const uint32_t size = ReflectionCubemap::Size;
		for (uint32_t i = 0; i < size * size; i++)
			bright += glm::length(ReflectionCubemap::UnpackTexel(cubemap.Texels[ReflectionCubemap::GetOffset(0, FindInCube(marker.Direction).Face) + i])) > 0.5f ? 1 : 0;
		// A box of 0.8 m at 5 m or more.
		CHECK(bright > 200);
		CHECK(bright < 1500);
		// Blurred, but still there.
		CHECK(glm::length(Look(cubemap, marker.Direction, 3)) > 2.0f * glm::length(Look(cubemap, -marker.Direction, 3)));
	}
	// Read back into a scene, it says it is current.
	CHECK(DescribeBakeProblem(probe.GetComponent<ReflectionProbeComponent>(), stage.World->GetWorldTransform(probe), &cubemap).empty());
}

TEST_CASE("A bake holds the light of volumes and other probes, and tells when it was taken inside something")
{
	Stage stage;
	// A closed room with a mirror for a floor; the lamp is the only light.
	stage.Mirror(0.1f);
	for (const glm::vec3& wall : { glm::vec3(-3.5f, 1.5f, 0.0f), glm::vec3(3.5f, 1.5f, 0.0f) })
		stage.Box(wall, { 1.0f, 3.0f, 6.0f }, glm::vec3(0.0f)).GetComponent<MaterialComponent>().AlbedoColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
	stage.Box({ 0.0f, 3.2f, 0.0f }, { 2.0f, 0.4f, 2.0f }, glm::vec3(4.0f));
	Entity probe = stage.Probe({ 0.0f, 1.5f, 0.0f }, { 6.0f, 3.0f, 6.0f }, nullptr);
	std::string error;
	const auto bake = [&](const ProbeBakeSettings& settings) {
		auto baked = BakeLighting(stage.Device, stage.World, settings, error);
		REQUIRE_MESSAGE(baked, error);
		return *baked;
	};
	const glm::vec3 wall(-1.0f, 0.0f, 0.1f), floor(0.05f, -1.0f, 0.05f);
	const auto alone = bake({}).Reflections[0].Cubemap;
	// All it has is the lamp's gloss.
	CHECK(Look(*alone, wall).r < 0.005f);
	// The mirror shows the lamp, which only the second pass sees in it.
	CHECK(Look(*alone, floor).r > 2.0f);

	Entity volume = stage.World->CreateEntity("Volume");
	volume.GetTransform().Translation = { 0.0f, 1.5f, 0.0f };
	auto& component = volume.AddComponent<IrradianceVolumeComponent>();
	component.Size = { 5.8f, 2.8f, 5.8f };
	component.Spacing = 1.0f;
	const BakedLighting both = bake({ .Bounces = 1 });
	REQUIRE(both.Volumes.size() == 1);
	const float lit = Look(*both.Reflections[0].Cubemap, wall).r;
	CHECK(lit > 0.02f);
	// One kind alone: the other keeps what it has, here a volume without light.
	const BakedLighting volumes = bake({ .Bounces = 1, .ReflectionProbes = false });
	CHECK(volumes.Reflections.empty());
	CHECK(bool(volumes.Volumes[0].Probes->Irradiance == both.Volumes[0].Probes->Irradiance));
	const BakedLighting probes = bake({ .IrradianceVolumes = false });
	CHECK(probes.Volumes.empty());
	CHECK(Look(*probes.Reflections[0].Cubemap, wall).r < 0.005f);
	const std::vector<uint8_t> file = both.Volumes[0].Probes->Serialize();
	stage.Project.WriteFile("Assets/V.bprobes", std::string(file.begin(), file.end()));
	component.Probes = "Assets/V.bprobes";
	CHECK(Look(*bake({ .IrradianceVolumes = false }).Reflections[0].Cubemap, wall).r == doctest::Approx(lit).epsilon(0.02));
	// The same again, to the bit.
	CHECK(bool(bake({ .Bounces = 1 }).Reflections[0].Cubemap->Texels == both.Reflections[0].Cubemap->Texels));

	probe.GetTransform().Translation = { -3.5f, 1.5f, 0.0f };
	const auto inside = bake({ .IrradianceVolumes = false }).Reflections[0].Cubemap;
	CHECK(inside->InsideShare > 0.9f);
	CHECK(inside->IsInsideGeometry());

	// Nothing of a kind to bake.
	probe.GetComponent<ReflectionProbeComponent>().Enabled = false;
	CHECK_FALSE(BakeLighting(stage.Device, stage.World, { .IrradianceVolumes = false }, error));
	CHECK(error.find("no enabled ReflectionProbe") != std::string::npos);
	probe.GetComponent<ReflectionProbeComponent>().Enabled = true;
	probe.GetComponent<ReflectionProbeComponent>().Offset.x = 3.0f;
	CHECK_FALSE(BakeLighting(stage.Device, stage.World, { .IrradianceVolumes = false }, error));
	CHECK(error.find("inside the box") != std::string::npos);
}

TEST_CASE("Probes replace the sky's reflection inside their box, the most important first, and only so many")
{
	Stage stage;
	stage.Mirror(0.2f);
	stage.Sky.GetComponent<SkyLightComponent>().Intensity = 1.0f;
	const Image open = stage.Draw();
	Entity probe = stage.Probe({ -10.0f, 0.0f, 0.0f }, { 20.0f, 4.0f, 30.0f }, nullptr);
	CHECK(Same(stage.Draw(), open));
	CHECK(stage.Renderer->GetStatistics().ReflectionProbes == 0);
	stage.Baked[probe.GetUUID()] = MakeUniform({ 0.5f, 0.0f, 0.0f });
	const Image half = stage.Draw();
	const size_t row = size_t{ Size } * (Size * 3 / 4);
	const glm::vec4 inside = half[row + 5], outside = half[row + Size - 5];
	INFO("inside ", inside.r, " ", inside.g, " ", inside.b);
	CHECK(inside.r > 0.35f);
	CHECK(inside.r < 0.55f);
	CHECK(inside.g == 0.0f);
	CHECK(inside.b == 0.0f);
	CHECK(outside == open[row + Size - 5]);
	// Coats reflect it too, here without a sky that could take its place.
	stage.Sky.GetComponent<SkyLightComponent>().Intensity = 0.0f;
	Entity coat = stage.Box({ -1.5f, 0.5f, 1.5f }, glm::vec3(1.0f), glm::vec3(0.0f));
	const auto red = [](const Image& image) {
		float sum = 0.0f;
		for (const glm::vec4& pixel : image)
			sum += pixel.r;
		return sum;
	};
	const float dull = red(stage.Draw());
	coat.GetComponent<MaterialComponent>().Clearcoat = 1.0f;
	coat.GetComponent<MaterialComponent>().ClearcoatRoughness = 0.1f;
	CHECK(red(stage.Draw()) > dull + 1.0f);
	stage.World->DestroyEntity(coat);
	stage.Sky.GetComponent<SkyLightComponent>().Intensity = 1.0f;

	for (uint32_t i = 0; i < MaxDrawnReflectionProbes + 2; i++)
		stage.Probe(glm::vec3(0.0f), glm::vec3(20.0f), MakeUniform({ 0.0f, 0.0f, static_cast<float>(i) * 0.1f })).GetComponent<ReflectionProbeComponent>().Priority = i + 1;
	const Image crowded = stage.Draw();
	CHECK(stage.Renderer->GetStatistics().ReflectionProbes == MaxDrawnReflectionProbes);
	CHECK(stage.Renderer->GetStatistics().ReflectionProbesSkipped == 3);
	CHECK(crowded[row + 5].b > 0.7f);
	CHECK(crowded[row + 5].r == 0.0f);
	// Behind the camera none is needed.
	stage.LookFrom({ 0.0f, 1.0f, 20.0f }, { 0.0f, 1.0f, 30.0f });
	stage.Draw();
	CHECK(stage.Renderer->GetStatistics().ReflectionProbes == 0);
	CHECK(stage.Renderer->GetStatistics().ReflectionProbesSkipped == 0);
}

TEST_CASE("A mirror shows what stands on it, and its probe where the picture has nothing")
{
	Stage stage;
	stage.Mirror(0.05f);
	stage.Box(s_BoxPosition, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	stage.Probe(glm::vec3(0.0f), glm::vec3(30.0f), MakeUniform({ 0.0f, 1.0f, 0.0f }));
	const Image without = stage.Draw();
	CHECK_FALSE(stage.Renderer->GetStatistics().SSRActive);
	stage.Post();
	const auto check = [&](const char* what) {
		CAPTURE(what);
		const Image image = stage.Draw();
		CHECK(stage.Renderer->GetStatistics().SSRActive);
		const Comparison found = Compare(stage, image, s_BoxPosition, IsRed, IsGreen);
		INFO("seen ", found.SeenRight, " of ", found.Seen, ", nothing ", found.NothingRight, " of ", found.Nothing);
		CHECK(found.Seen > 40);
		CHECK(found.SeenRight >= found.Seen * 97 / 100);
		CHECK(found.Nothing > 300);
		CHECK(found.NothingRight == found.Nothing);
		// Nothing comes from what came before.
		CHECK(Same(stage.Draw(), image));
		return image;
	};
	const Image image = check("perspective");
	const Comparison before = Compare(stage, without, s_BoxPosition, IsRed, IsGreen);
	CHECK(before.SeenRight == 0);
	CHECK(before.NothingRight == before.Nothing);
	// The box itself, and all else that is no floor, stays as it was.
	const size_t middle = size_t{ Size } * (Size / 2 - 8) + Size / 2;
	CHECK(without[middle].r > 0.9f);
	CHECK(image[middle] == without[middle]);

	stage.Renderer->SetRenderScale(0.77f);
	check("smaller");
	stage.Renderer->SetRenderScale(1.0f);
	stage.Renderer->SetViewportSize(150, 101);
	stage.Camera.Projection = glm::perspective(glm::radians(50.0f), 150.0f / 101.0f, stage.Camera.Near, stage.Camera.Far);
	check("wide");
	stage.Renderer->SetViewportSize(Size, Size);
	stage.LookFrom({ -2.5f, 0.7f, 1.5f }, { 0.0f, 0.1f, 0.0f });
	check("low, from the side");
	stage.LookFrom({ 0.6f, 2.0f, 4.0f }, { 0.0f, 0.2f, 0.0f });
	stage.Camera.Projection = glm::ortho(-2.0f, 2.0f, -2.0f, 2.0f, stage.Camera.Near, stage.Camera.Far);
	check("orthographic");
}

TEST_CASE("Rays pass behind what is thinner than they are deep")
{
	Stage stage;
	stage.Mirror(0.05f);
	stage.Box(s_BoxPosition, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	auto& post = stage.Post();
	// Hangs before the lower part of the box, two meters nearer: rays to the upper part cross it on the screen.
	stage.Box({ 0.26f, 0.77f, 2.0f }, { 2.0f, 0.08f, 0.08f }, { 0.0f, 0.0f, 1.0f });
	const auto measure = [&] {
		const Image image = stage.Draw();
		uint32_t right = 0, all = 0;
		for (uint32_t y = 2; y + 2 < Size; y++)
			for (uint32_t x = 2; x + 2 < Size; x++)
			{
				if (Classify(stage, x, y, s_BoxPosition) != Mirrored::Seen)
					continue;
				const Stage::Ray ray = stage.GetRay(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
				const Stage::Ray mirrored{ ray.Origin - ray.Direction * (ray.Origin.y / ray.Direction.y), ray.Direction * glm::vec3(1.0f, -1.0f, 1.0f) };
				if ((mirrored.Origin + mirrored.Direction * HitBox(mirrored, s_BoxPosition)->first).y < 0.4f)
					continue;
				all++;
				right += IsRed(image[size_t{ y } * Size + x]) ? 1 : 0;
			}
		REQUIRE(all > 40);
		return static_cast<float>(right) / static_cast<float>(all);
	};
	CHECK(measure() > 0.95f);
	// Taken to be that thick, it stops them.
	post.SSRThickness = 10.0f;
	CHECK(measure() < 0.5f);
}

TEST_CASE("Reflections end where the settings say")
{
	Stage stage;
	Entity floor = stage.Mirror(0.05f);
	stage.Box(s_BoxPosition, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	auto& post = stage.Post();
	const auto seen = [&] {
		const Image image = stage.Draw();
		const Comparison found = Compare(stage, image, s_BoxPosition, IsRed, [](const glm::vec4&) { return true; });
		return static_cast<float>(found.SeenRight) / static_cast<float>(found.Seen);
	};
	CHECK(seen() > 0.95f);
	post.SSRMaxDistance = 0.3f;
	CHECK(seen() < 0.5f);
	post.SSRMaxDistance = 30.0f;
	floor.GetComponent<MaterialComponent>().Roughness = 0.6f;
	CHECK(seen() == 0.0f);
	CHECK(stage.Renderer->GetStatistics().SSRActive);
	floor.GetComponent<MaterialComponent>().Roughness = 0.05f;

	// Where it does not run at all, the picture is the one without it.
	const auto off = [&](const char* what) {
		CAPTURE(what);
		stage.Draw();
		CHECK_FALSE(stage.Renderer->GetStatistics().SSRActive);
	};
	Suevite::Project::GetActive()->GetConfig().Graphics.SSRQuality = GraphicsQuality::Off;
	off("quality");
	Suevite::Project::GetActive()->GetConfig().Graphics.SSRQuality = GraphicsQuality::Low;
	CHECK(seen() > 0.95f);
	stage.World->GetRendererSettings().DebugView = RendererDebugView::Normals;
	off("debug view");
	stage.World->GetRendererSettings().DebugView = RendererDebugView::None;
	post.SSRMaxRoughness = 0.0f;
	off("no roughness");
	post.SSRMaxRoughness = 0.5f;
	CHECK(seen() > 0.95f);
}

TEST_CASE("Rough surfaces blur what they reflect but keep its light")
{
	Stage stage;
	Entity floor = stage.Mirror(0.05f);
	stage.Box(s_BoxPosition, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	auto& post = stage.Post();
	post.SSRMaxRoughness = 1.0f;
	const auto measure = [&] {
		const Image image = stage.Draw();
		float sum = 0.0f, steepest = 0.0f;
		const auto isBox = [&](uint32_t x, uint32_t y) { return HitBox(stage.GetRay(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f), s_BoxPosition, BoxHalf * 1.05f).has_value(); };
		for (uint32_t y = 0; y < Size; y++)
			for (uint32_t x = 1; x < Size; x++)
			{
				if (isBox(x, y))
					continue;
				const float here = image[size_t{ y } * Size + x].r;
				sum += here;
				if (!isBox(x - 1, y))
					steepest = std::max(steepest, std::abs(here - image[size_t{ y } * Size + x - 1].r));
			}
		return std::pair(sum, steepest);
	};
	const auto [sharpLight, sharpEdge] = measure();
	floor.GetComponent<MaterialComponent>().Roughness = 0.35f;
	const auto [blurredLight, blurredEdge] = measure();
	INFO("light ", sharpLight, " and ", blurredLight, ", edges ", sharpEdge, " and ", blurredEdge);
	CHECK(blurredEdge < sharpEdge * 0.7f);
	CHECK(blurredLight > sharpLight * 0.6f);
	CHECK(blurredLight < sharpLight * 1.4f);
}

TEST_CASE("Reflections work with surface shaders, masks, temporal antialiasing, fog and lower occlusion")
{
	Stage stage;
	Entity floor = stage.Mirror(0.05f);
	stage.Box(s_BoxPosition, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	stage.Probe(glm::vec3(0.0f), glm::vec3(30.0f), MakeUniform({ 0.0f, 1.0f, 0.0f }));
	auto& post = stage.Post();
	const Image built = stage.Draw();
	stage.Project.WriteFile("Assets/S.bshader", "void SurfaceMain(SurfaceInput fragment, inout Surface surface) { surface.Albedo = vec3(1); surface.Metallic = 1.0; surface.Roughness = 0.05; }\n");
	stage.Project.WriteFile("Assets/M.bmaterial", R"({"Version":1,"Shader":"Assets/S.bshader"})");
	MaterialComponent plain = floor.GetComponent<MaterialComponent>();
	floor.GetComponent<MaterialComponent>() = {};
	floor.GetComponent<MaterialComponent>().Material = "Assets/M.bmaterial";
	CHECK(Same(stage.Draw(), built));
	post.SSREnabled = false;
	CHECK_FALSE(Same(stage.Draw(), built));
	post.SSREnabled = true;
	CHECK(Same(stage.Draw(), built));
	floor.GetComponent<MaterialComponent>() = std::move(plain);

	// Fog dims either kind of reflection by what lies between it and the camera.
	Entity fog = stage.World->CreateEntity("Fog");
	auto& component = fog.AddComponent<FogComponent>();
	component.Color = glm::vec3(0.0f);
	component.Density = 0.15f;
	component.HeightFalloff = 0.0f;
	const auto left = [&](float meters) { return std::exp(-component.Density * meters); };
	const Image foggy = stage.Draw();
	float reflectedError = 0.0f, probeError = 0.0f;
	uint32_t reflected = 0;
	for (uint32_t y = 2; y + 2 < Size; y++)
		for (uint32_t x = 2; x + 2 < Size; x++)
		{
			const Mirrored kind = Classify(stage, x, y, s_BoxPosition);
			const Stage::Ray ray = stage.GetRay(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
			const glm::vec3 point = ray.Origin - ray.Direction * (ray.Origin.y / ray.Direction.y);
			const float floorLeft = left(glm::distance(point, stage.Camera.Position));
			const glm::vec4& clear = built[size_t{ y } * Size + x];
			const glm::vec4& pixel = foggy[size_t{ y } * Size + x];
			if (kind == Mirrored::Nothing)
				probeError = std::max(probeError, std::abs(pixel.g / clear.g - floorLeft));
			else if (kind == Mirrored::Seen && IsRed(clear))
			{
				// The picture shows the box through the fog before it.
				const Stage::Ray mirrored{ point, ray.Direction * glm::vec3(1.0f, -1.0f, 1.0f) };
				const glm::vec3 there = point + mirrored.Direction * HitBox(mirrored, s_BoxPosition)->first;
				reflectedError = std::max(reflectedError, std::abs(pixel.r / clear.r - floorLeft * left(glm::distance(there, stage.Camera.Position))));
				reflected++;
			}
		}
	INFO("reflected ", reflected, ", errors ", reflectedError, " and ", probeError);
	CHECK(reflected > 40);
	CHECK(reflectedError < 0.02f);
	CHECK(probeError < 0.02f);
	stage.World->DestroyEntity(fog);

	post.TAAEnabled = true;
	for (int i = 0; i < 16; i++)
		stage.Draw();
	CHECK(stage.Renderer->GetStatistics().TAAActive);
	CHECK(stage.Renderer->GetStatistics().SSRActive);
	const Comparison steady = Compare(stage, stage.Draw(), s_BoxPosition, IsRed, IsGreen);
	CHECK(steady.SeenRight >= steady.Seen * 90 / 100);
	CHECK(steady.NothingRight >= steady.Nothing * 99 / 100);
}

TEST_CASE("Failures are reported and leave the renderer working")
{
	Stage stage;
	stage.Mirror(0.05f);
	stage.Box(s_BoxPosition, glm::vec3(1.0f), { 1.0f, 0.0f, 0.0f });
	const Image plain = stage.Draw();
	Entity probe = stage.Probe(glm::vec3(0.0f), glm::vec3(30.0f), MakeUniform({ 0.0f, 1.0f, 0.0f }));
	std::string error;
	{
		const uint32_t before = stage.Device->GetFailureCount();
		stage.Device->FailTexture("ReflectionProbes");
		for (int i = 0; i < 3; i++)
		{
			stage.Renderer->Render(*stage.World, stage.Camera, 1.0f / 60.0f);
			CHECK(stage.Renderer->GetStatistics().Failed);
		}
		// One attempt, not one a frame.
		CHECK(stage.Device->GetFailureCount() == before + 1);
		// The bake's first pass has no pictures to show, its second has.
		CHECK_FALSE(BakeLighting(stage.Device, stage.World, {}, error));
		CHECK(error.find("failed to render") != std::string::npos);
		probe.GetComponent<ReflectionProbeComponent>().Enabled = false;
		CHECK(Same(stage.Draw(), plain));
		stage.Device->FailTexture({});
		probe.GetComponent<ReflectionProbeComponent>().Enabled = true;
		CHECK_FALSE(Same(stage.Draw(), plain));
	}
	for (const char* texture : { "ReflectionPictures", "ReflectionFiltered" })
	{
		stage.Device->FailTexture(texture);
		CHECK_FALSE(BakeLighting(stage.Device, stage.World, {}, error));
		CHECK(error.find("could not be created") != std::string::npos);
	}
	stage.Device->FailTexture({});
	auto& post = stage.Post();
	post.SSREnabled = false;
	const Image probed = stage.Draw();
	post.SSREnabled = true;
	for (const char* texture : { "SceneReflection", "SceneSpecular", "ReflectionLight", "ReflectionRadius", "ReflectionColorChain", "ReflectionDepthChain" })
	{
		CAPTURE(texture);
		stage.Device->FailTexture(texture);
		stage.Renderer->Render(*stage.World, stage.Camera, 1.0f / 60.0f);
		CHECK(stage.Renderer->GetStatistics().Failed);
		stage.Device->FailTexture({});
		CHECK_FALSE(Same(stage.Draw(), probed));
		post.SSREnabled = false;
		CHECK(Same(stage.Draw(), probed));
		post.SSREnabled = true;
	}
}
