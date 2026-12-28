#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "FailingDevice.h"
#include "GPUFixture.h"

#include "../Source/TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/IrradianceProbes.h>
#include <Suevite/Renderer/IrradianceVolumes.h>
#include <Suevite/Renderer/ProbeBaker.h>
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
#include <map>
#include <string>
#include <vector>

using namespace Suevite;

namespace {

	constexpr uint32_t Size = 96;
	using Image = std::vector<glm::vec4>;

	// Every direction and probe different, but smooth enough for half floats.
	IrradianceProbes MakePattern(const glm::uvec3& counts, const glm::vec3& size)
	{
		IrradianceProbes probes;
		probes.Counts = counts;
		probes.Size = size;
		probes.Allocate();
		for (size_t i = 0; i < probes.Irradiance.size(); i++)
			probes.Irradiance[i] = glm::packHalf1x16(0.5f + static_cast<float>(i * 7919 % 97) / 97.0f);
		for (size_t i = 0; i < probes.Distance.size(); i += 2)
		{
			const float mean = 0.2f + static_cast<float>(i * 7919 % 89) / 200.0f;
			probes.Distance[i] = static_cast<uint16_t>(mean * 65535.0f);
			probes.Distance[i + 1] = static_cast<uint16_t>((mean * mean + 0.01f) * 65535.0f);
		}
		probes.Valid[1] = 0;
		return probes;
	}

	Ref<const IrradianceProbes> MakeUniform(const glm::vec3& light)
	{
		IrradianceProbes probes;
		probes.Counts = glm::uvec3(1);
		probes.Size = glm::vec3(20.0f);
		probes.Allocate();
		for (size_t i = 0; i < probes.Irradiance.size(); i++)
			probes.Irradiance[i] = glm::packHalf1x16(light[static_cast<glm::length_t>(i % 3)]);
		return CreateRef<const IrradianceProbes>(std::move(probes));
	}

	glm::vec3 AverageLight(const IrradianceProbes& probes, uint32_t probe)
	{
		glm::vec3 sum(0.0f);
		for (uint32_t i = 0; i < IrradianceProbes::IrradianceValues; i++)
			sum[static_cast<glm::length_t>(i % 3)] += glm::unpackHalf1x16(probes.Irradiance[size_t{ probe } * IrradianceProbes::IrradianceValues + i]);
		return sum * 3.0f / static_cast<float>(IrradianceProbes::IrradianceValues);
	}

	// Only what a test adds gives light.
	struct Stage
	{
		SueviteTest::TempProject Project{ "IrradianceGPU" };
		Scope<GraphicsDevice> Graphics = CreateTestGraphics();
		nvrhi::RefCountPtr<Tests::FailingDevice> Device = nvrhi::RefCountPtr<Tests::FailingDevice>::Create(new Tests::FailingDevice(Graphics->GetDevice()));
		Scope<SceneRenderer> Renderer = CreateScope<SceneRenderer>(Device);
		Ref<Scene> World = CreateRef<Scene>();
		Entity Sky;
		RenderCamera Camera;
		std::map<UUID, Ref<const IrradianceProbes>> Baked;

		Stage()
		{
			AssetManager::Clear();
			REQUIRE(Renderer->Initialize());
			Renderer->SetViewportSize(Size, Size);
			Renderer->SetProbesResolver([this](UUID entity, const IrradianceVolumeComponent&) { return Baked[entity]; });
			Sky = World->CreateEntity("Sky");
			auto& sky = Sky.AddComponent<SkyLightComponent>();
			sky.Intensity = 0.0f;
			sky.ShowBackground = false;
			World->GetRendererSettings().AmbientColor = glm::vec3(0.0f);
			World->GetRendererSettings().SSAOEnabled = false;
			Look({ 1.0f, 3.0f, 5.0f }, glm::vec3(0.0f));
		}
		~Stage()
		{
			CHECK(Graphics->GetValidationErrorCount() == 0);
			Renderer.reset();
			AssetManager::Clear();
		}

		void Look(const glm::vec3& from, const glm::vec3& at)
		{
			Camera.Position = from;
			Camera.View = glm::lookAt(from, at, glm::vec3(0.0f, 1.0f, 0.0f));
			Camera.Near = 0.1f;
			Camera.Far = 50.0f;
			Camera.Projection = glm::perspective(glm::radians(60.0f), 1.0f, Camera.Near, Camera.Far);
		}
		Entity Box(const glm::vec3& position, const glm::vec3& scale, const glm::vec3& albedo, const glm::vec3& emission = glm::vec3(0.0f))
		{
			Entity box = World->CreateEntity("Box");
			box.AddComponent<MeshComponent>().Mesh = "builtin://Cube";
			box.GetTransform().Translation = position;
			box.GetTransform().Scale = scale;
			auto& material = box.AddComponent<MaterialComponent>();
			material.AlbedoColor = glm::vec4(albedo, 1.0f);
			material.EmissiveColor = emission;
			material.EmissiveIntensity = 1.0f;
			material.Roughness = 1.0f;
			material.Metallic = 0.0f;
			return box;
		}
		// Six slabs around a space.
		std::array<Entity, 6> Room(const glm::vec3& center, const glm::vec3& size, const glm::vec3& albedo, const glm::vec3& emission)
		{
			std::array<Entity, 6> walls;
			for (glm::length_t i = 0; i < 6; i++)
			{
				glm::vec3 scale = size + 0.4f, offset(0.0f);
				scale[i / 2] = 0.2f;
				offset[i / 2] = (size[i / 2] * 0.5f + 0.1f) * (i % 2 == 0 ? 1.0f : -1.0f);
				walls[static_cast<size_t>(i)] = Box(center + offset, scale, albedo, emission);
			}
			return walls;
		}
		Entity Volume(const glm::vec3& position, const glm::vec3& size, float spacing)
		{
			Entity entity = World->CreateEntity("Volume");
			entity.GetTransform().Translation = position;
			auto& volume = entity.AddComponent<IrradianceVolumeComponent>();
			volume.Size = size;
			volume.Spacing = spacing;
			volume.BlendDistance = 0.0f;
			return entity;
		}
		std::vector<BakedIrradianceVolume> Bake(uint32_t bounces)
		{
			std::string error;
			auto baked = BakeLighting(Device, World, { .Bounces = bounces }, error);
			REQUIRE_MESSAGE(baked, error);
			return std::move(baked->Volumes);
		}
		// The linear picture before tonemapping.
		Image Draw()
		{
			Renderer->Render(*World, Camera, 1.0f / 60.0f);
			REQUIRE_FALSE(Renderer->GetStatistics().Failed);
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
				std::array<uint16_t, 4> texel{};
				std::memcpy(texel.data(), data + i / Size * pitch + i % Size * sizeof(texel), sizeof(texel));
				image[i] = { glm::unpackHalf1x16(texel[0]), glm::unpackHalf1x16(texel[1]), glm::unpackHalf1x16(texel[2]), glm::unpackHalf1x16(texel[3]) };
			}
			Device->unmapStagingTexture(staging);
			return image;
		}
	};

	// Compared as bytes, so a failure does not print a picture.
	bool Same(const Image& a, const Image& b)
	{
		return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::vec4)) == 0;
	}

}

TEST_CASE("The shader lights surfaces as the CPU's version of the formulas says")
{
	Stage stage;
	stage.Box({ 0.0f, -0.5f, 0.0f }, { 12.0f, 1.0f, 12.0f }, glm::vec3(1.0f));
	Entity first = stage.Volume({ 0.5f, 0.6f, 0.0f }, { 4.0f, 2.0f, 5.0f }, 1.0f);
	first.GetTransform().SetRotationEuler(glm::radians(glm::vec3(5.0f, 30.0f, 10.0f)));
	first.GetComponent<IrradianceVolumeComponent>().Priority = 1;
	first.GetComponent<IrradianceVolumeComponent>().Intensity = 1.5f;
	first.GetComponent<IrradianceVolumeComponent>().BlendDistance = 1.0f;
	Entity second = stage.Volume({ -1.0f, 0.5f, 0.0f }, { 6.0f, 3.0f, 6.0f }, 2.0f);
	const auto place = [&] { return CollectIrradianceVolumes(*stage.World, [&](UUID entity, const IrradianceVolumeComponent&) { return stage.Baked[entity]; }); };

	// What a pixel makes of light 1, by its angle to the camera: the same for any light.
	Entity uniform = stage.Volume(glm::vec3(0.0f), glm::vec3(20.0f), 20.0f);
	uniform.GetComponent<IrradianceVolumeComponent>().Priority = 9;
	stage.Baked[uniform.GetUUID()] = MakeUniform(glm::vec3(1.0f));
	const Image reflected = stage.Draw();
	CHECK(stage.Renderer->GetStatistics().IrradianceVolumes == 1);
	uniform.GetComponent<IrradianceVolumeComponent>().Enabled = false;

	stage.Baked[first.GetUUID()] = CreateRef<const IrradianceProbes>(MakePattern({ 4, 2, 5 }, { 4.0f, 2.0f, 5.0f }));
	stage.Baked[second.GetUUID()] = CreateRef<const IrradianceProbes>(MakePattern({ 3, 2, 3 }, { 6.0f, 3.0f, 6.0f }));
	const Image image = stage.Draw();
	CHECK(stage.Renderer->GetStatistics().IrradianceVolumes == 2);
	const std::vector<PlacedIrradianceVolume> volumes = place();
	REQUIRE(volumes.size() == 2);

	const glm::mat4 inverse = glm::inverse(stage.Camera.Projection * stage.Camera.View);
	const glm::vec3 up(0.0f, 1.0f, 0.0f);
	float largest = 0.0f, brightest = 0.0f, darkest = 100.0f;
	uint32_t compared = 0, mixed = 0;
	for (uint32_t y = 2; y < Size; y += 3)
		for (uint32_t x = 2; x < Size; x += 3)
		{
			const glm::vec2 ndc((static_cast<float>(x) + 0.5f) / Size * 2.0f - 1.0f, 1.0f - (static_cast<float>(y) + 0.5f) / Size * 2.0f);
			const glm::vec4 through = inverse * glm::vec4(ndc, 0.5f, 1.0f);
			const glm::vec3 direction = glm::normalize(glm::vec3(through) / through.w - stage.Camera.Position);
			const glm::vec3 point = stage.Camera.Position - direction * (stage.Camera.Position.y / direction.y);
			if (direction.y >= -0.05f || std::max(std::abs(point.x), std::abs(point.z)) > 5.5f)
				continue;
			const glm::vec4 light = SampleIrradiance(volumes, point, up, up);
			const glm::vec4& unit = reflected[size_t{ y } * Size + x];
			const glm::vec4& pixel = image[size_t{ y } * Size + x];
			REQUIRE(unit.r > 0.5f);
			for (glm::length_t channel = 0; channel < 3; channel++)
				largest = std::max(largest, std::abs(pixel[channel] / unit[channel] - light[channel]));
			compared++;
			mixed += light.a > 0.01f && light.a < 0.99f ? 1 : 0;
			brightest = std::max(brightest, light.r);
			darkest = std::min(darkest, light.r);
		}
	INFO("compared ", compared, ", mixed ", mixed, ", light ", darkest, " to ", brightest, ", largest difference ", largest);
	CHECK(compared > 300);
	CHECK(brightest - darkest > 0.5f);
	// GPUs filter with 8 bits of fraction.
	CHECK(largest < 0.03f);
}

TEST_CASE("Volumes replace the sky's light and the ambient color inside their box only")
{
	Stage stage;
	stage.Box({ 0.0f, -0.5f, 0.0f }, { 12.0f, 1.0f, 12.0f }, glm::vec3(1.0f));
	stage.World->GetRendererSettings().AmbientColor = { 0.0f, 0.5f, 0.0f };
	stage.Sky.GetComponent<SkyLightComponent>().Intensity = 1.0f;
	const Image open = stage.Draw();
	Entity volume = stage.Volume({ -3.0f, 0.0f, 0.0f }, { 6.0f, 4.0f, 30.0f }, 30.0f);
	// Not baked: nothing changes.
	CHECK(Same(stage.Draw(), open));
	CHECK(stage.Renderer->GetStatistics().IrradianceVolumes == 0);
	stage.Baked[volume.GetUUID()] = MakeUniform({ 0.25f, 0.0f, 0.0f });
	volume.GetComponent<IrradianceVolumeComponent>().BlendDistance = 0.0f;
	// The baked box is what counts, 20 m wide here.
	volume.GetTransform().Translation.x = -10.0f;
	const Image half = stage.Draw();
	const size_t row = size_t{ Size } * (Size * 2 / 3);
	const glm::vec4 inside = half[row + 5], outside = half[row + Size - 5];
	INFO("inside ", inside.r, " ", inside.g, " ", inside.b);
	CHECK(inside.r > 0.2f);
	CHECK(inside.r < 0.35f);
	// Neither the sky's blue nor the ambient green, reflections included.
	CHECK(inside.g < 0.02f);
	CHECK(inside.b < 0.02f);
	CHECK(outside == open[row + Size - 5]);
	volume.GetComponent<IrradianceVolumeComponent>().Enabled = false;
	CHECK(Same(stage.Draw(), open));

	// More volumes in view than are drawn: the ones that count most are.
	for (int i = 0; i < 6; i++)
	{
		Entity extra = stage.Volume(glm::vec3(0.0f), glm::vec3(20.0f), 20.0f);
		extra.GetComponent<IrradianceVolumeComponent>().Priority = static_cast<uint32_t>(i);
		stage.Baked[extra.GetUUID()] = MakeUniform(glm::vec3(static_cast<float>(i)));
	}
	Entity behind = stage.Volume({ 0.0f, 0.0f, 60.0f }, glm::vec3(20.0f), 20.0f);
	stage.Baked[behind.GetUUID()] = MakeUniform(glm::vec3(1.0f));
	CHECK(stage.Draw()[row + 5].r > 4.0f);
	CHECK(stage.Renderer->GetStatistics().IrradianceVolumes == MaxDrawnIrradianceVolumes);
	CHECK(stage.Renderer->GetStatistics().IrradianceVolumesSkipped == 2);
}

TEST_CASE("Lit particles take the baked light")
{
	Stage stage;
	Entity volume = stage.Volume(glm::vec3(0.0f), glm::vec3(20.0f), 20.0f);
	stage.Baked[volume.GetUUID()] = MakeUniform({ 0.5f, 0.25f, 0.0f });
	Entity emitter = stage.World->CreateEntity("Particles");
	auto& particles = emitter.AddComponent<ParticleEmitterComponent>();
	particles.Rate = 0.0f;
	particles.BurstCount = 1;
	particles.SpeedMin = particles.SpeedMax = 0.0f;
	particles.LifetimeMin = particles.LifetimeMax = 100.0f;
	particles.Duration = 100.0f;
	particles.StartSize = particles.EndSize = 3.0f;
	particles.StartColor = particles.EndColor = glm::vec4(1.0f);
	particles.Blend = ParticleBlendMode::Alpha;
	particles.Lit = true;
	stage.World->OnRuntimeStart();
	stage.World->OnUpdate(1.0f / 60.0f);
	const glm::vec4 pixel = stage.Draw()[size_t{ Size } * Size / 2 + Size / 2];
	INFO("pixel ", pixel.r, " ", pixel.g, " ", pixel.b);
	CHECK(pixel.r > 0.4f);
	CHECK(pixel.r == doctest::Approx(pixel.g * 2.0f).epsilon(0.02));
	CHECK(pixel.b == 0.0f);
	stage.World->OnRuntimeStop();
}

TEST_CASE("Baked light comes from where its source is, whichever way the volume is turned")
{
	Stage stage;
	Entity lamp = stage.Box(glm::vec3(0.0f), glm::vec3(0.6f), glm::vec3(0.0f), glm::vec3(20.0f));
	Entity volume = stage.Volume({ 1.0f, 2.0f, 3.0f }, glm::vec3(1.0f), 1.0f);
	for (const glm::vec3 rotation : { glm::vec3(0.0f), glm::vec3(20.0f, 70.0f, -35.0f) })
		// No two axes alike, so that a flipped or swapped one shows, on each of the six pictures.
		for (const glm::vec3 offset : { glm::vec3(3.0f, 1.0f, -0.5f), glm::vec3(-3.0f, 0.5f, 1.0f), glm::vec3(0.5f, 3.0f, 1.0f), glm::vec3(1.0f, -3.0f, 0.5f), glm::vec3(-1.0f, 0.5f, 3.0f), glm::vec3(0.5f, 1.0f, -3.0f) })
		{
			volume.GetTransform().SetRotationEuler(glm::radians(rotation));
			lamp.GetTransform().Translation = volume.GetTransform().Translation + offset;
			const auto baked = stage.Bake(1);
			const auto volumes = CollectIrradianceVolumes(*stage.World, [&](UUID, const IrradianceVolumeComponent&) { return baked[0].Probes; });
			glm::vec3 from(0.0f);
			for (uint32_t i = 0; i < 256; i++)
			{
				const glm::vec3 normal = Octahedral::TexelDirection(i % 16, i / 16, 16);
				from += normal * SampleIrradiance(volumes, volume.GetTransform().Translation, glm::vec3(0.0f), normal).r;
			}
			const float agreement = glm::dot(glm::normalize(from), glm::normalize(offset));
			INFO("offset ", offset.x, " ", offset.y, " ", offset.z, ", light from ", from.x, " ", from.y, " ", from.z);
			CHECK(agreement > 0.99f);
		}
}

TEST_CASE("Light adds up bounce by bounce in a closed, glowing room")
{
	Stage stage;
	stage.Room(glm::vec3(0.0f), { 4.0f, 3.0f, 4.0f }, glm::vec3(0.5f), glm::vec3(1.0f, 0.5f, 0.0f));
	Entity volume = stage.Volume(glm::vec3(0.0f), { 4.0f, 3.0f, 4.0f }, 1.0f);
	// The sky does not get in, bright as it is.
	stage.Sky.GetComponent<SkyLightComponent>().Intensity = 1.0f;
	std::array<glm::vec3, 3> light{};
	for (uint32_t bounces = 1; bounces <= 3; bounces++)
	{
		const auto baked = stage.Bake(bounces);
		REQUIRE(baked.size() == 1);
		CHECK(baked[0].Entity == volume.GetUUID());
		CHECK(baked[0].Probes->Counts == glm::uvec3(4, 3, 4));
		CHECK(baked[0].Probes->GetInvalidCount() == 0);
		light[bounces - 1] = AverageLight(*baked[0].Probes, 21);
		INFO("bounce ", bounces, ": ", light[bounces - 1].r, " ", light[bounces - 1].g, " ", light[bounces - 1].b);
		CHECK(light[bounces - 1].g == doctest::Approx(light[bounces - 1].r * 0.5f).epsilon(0.01));
		CHECK(light[bounces - 1].b < 0.001f);
	}
	// First only the glow itself, 1 from everywhere; then each bounce the same share of the one before: half as diffuse
	// light, and a little as reflection.
	CHECK(light[0].r == doctest::Approx(1.0f).epsilon(0.005));
	const float share = light[1].r - light[0].r;
	CHECK(share > 0.48f);
	CHECK(share < 0.6f);
	CHECK((light[2].r - light[1].r) / share == doctest::Approx(share).epsilon(0.03));
	// The scene is as it was.
	CHECK(volume.GetComponent<IrradianceVolumeComponent>().Probes.empty());
	CHECK(stage.World->GetEntityByUUID(stage.Sky.GetUUID()).HasComponent<SkyLightComponent>());
}

TEST_CASE("A bake sees the hidden sky and what stays, and walls keep light and dark apart")
{
	Stage stage;
	// Two rooms side by side with one thin wall between them; the left one glows.
	const auto lit = stage.Room({ -2.1f, 0.0f, 0.0f }, { 4.0f, 3.0f, 4.0f }, glm::vec3(0.5f), glm::vec3(1.0f));
	const auto dark = stage.Room({ 2.1f, 0.0f, 0.0f }, { 4.0f, 3.0f, 4.0f }, glm::vec3(0.5f), glm::vec3(0.0f));
	stage.World->DestroyEntity(lit[0]);
	stage.Volume(glm::vec3(0.0f), { 8.0f, 3.0f, 4.0f }, 1.0f);
	// Would light the dark room, but it moves.
	Entity lamp = stage.Box({ 2.0f, 0.3f, 0.2f }, glm::vec3(0.5f), glm::vec3(0.5f), glm::vec3(50.0f));
	lamp.AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
	auto baked = stage.Bake(3);
	auto volumes = CollectIrradianceVolumes(*stage.World, [&](UUID, const IrradianceVolumeComponent&) { return baked[0].Probes; });
	const glm::vec3 right(1.0f, 0.0f, 0.0f);
	const float bright = SampleIrradiance(volumes, { -0.25f, 0.2f, 0.3f }, -right, -right).r;
	const float leaked = SampleIrradiance(volumes, { 0.05f, 0.2f, 0.3f }, right, right).r;
	INFO("lit side ", bright, ", dark side ", leaked);
	CHECK(bright > 1.0f);
	CHECK(leaked < bright * 0.01f);

	// Open the dark room's roof: the sky lights it, though the camera is not shown it.
	stage.World->DestroyEntity(dark[2]);
	auto& sky = stage.Sky.GetComponent<SkyLightComponent>();
	sky.Intensity = 1.0f;
	const auto hidden = stage.Bake(1);
	const uint32_t probe = 6 + 8 * (1 + 3 * 1);
	CHECK(AverageLight(*hidden[0].Probes, probe).b > 0.05f);
	sky.ShowBackground = true;
	const auto shown = stage.Bake(1);
	CHECK(bool(shown[0].Probes->Irradiance == hidden[0].Probes->Irradiance));
}

TEST_CASE("A bake sees the decals on what stays")
{
	Stage stage;
	stage.Room(glm::vec3(0.0f), glm::vec3(3.0f), glm::vec3(0.5f), glm::vec3(0.0f));
	stage.Volume(glm::vec3(0.0f), glm::vec3(1.0f), 1.0f);
	CHECK(AverageLight(*stage.Bake(1)[0].Probes, 0) == glm::vec3(0.0f));
	// Glows on the wall at -Z; decals project along -Z.
	Entity decal = stage.World->CreateEntity("Decal");
	decal.GetTransform().Translation = { 0.0f, 0.0f, -1.5f };
	auto& component = decal.AddComponent<DecalComponent>();
	component.Size = { 2.0f, 2.0f, 0.3f };
	component.EmissiveColor = { 1.0f, 0.5f, 0.0f };
	const glm::vec3 light = AverageLight(*stage.Bake(1)[0].Probes, 0);
	CHECK(light.r > 0.05f);
	CHECK(light.g == doctest::Approx(light.r * 0.5f).epsilon(0.01));
	CHECK(light.b == 0.0f);
	// One carried by something that moves is left out with it.
	Entity crate = stage.World->CreateEntity("Crate");
	crate.AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
	REQUIRE(stage.World->SetParent(decal, crate));
	CHECK(AverageLight(*stage.Bake(1)[0].Probes, 0) == glm::vec3(0.0f));
}

TEST_CASE("Probes inside single-sided geometry are found, and nothing leaks out of it")
{
	Stage stage;
	stage.Sky.GetComponent<SkyLightComponent>().Intensity = 1.0f;
	// Culled from inside, the block would show its probe the sky.
	stage.Box({ 0.5f, 0.0f, 0.0f }, glm::vec3(0.9f), glm::vec3(0.5f));
	stage.Volume(glm::vec3(0.0f), { 4.0f, 1.0f, 1.0f }, 1.0f);
	const auto baked = stage.Bake(1);
	CHECK(bool(baked[0].Probes->Valid == std::vector<uint8_t>{ 1, 1, 0, 1 }));
	// Filled from its neighbors.
	const glm::vec3 filled = AverageLight(*baked[0].Probes, 2);
	CHECK(filled.b == doctest::Approx((AverageLight(*baked[0].Probes, 1).b + AverageLight(*baked[0].Probes, 3).b) * 0.5f).epsilon(0.01));
}

TEST_CASE("Failures are reported and leave the renderer working")
{
	Stage stage;
	stage.Box({ 0.0f, -0.5f, 0.0f }, { 12.0f, 1.0f, 12.0f }, glm::vec3(1.0f));
	std::string error;
	CHECK_FALSE(BakeLighting(stage.Device, stage.World, {}, error));
	CHECK(error.find("no enabled IrradianceVolume") != std::string::npos);
	const Image unlit = stage.Draw();
	Entity volume = stage.Volume(glm::vec3(0.0f), glm::vec3(20.0f), 20.0f);
	volume.GetComponent<IrradianceVolumeComponent>().Spacing = 0.5f;
	CHECK_FALSE(BakeLighting(stage.Device, stage.World, {}, error));
	CHECK(error.find("at most 8192") != std::string::npos);
	volume.GetComponent<IrradianceVolumeComponent>().Spacing = 20.0f;
	CHECK_FALSE(BakeLighting(stage.Device, stage.World, { .Bounces = 0 }, error));

	stage.Baked[volume.GetUUID()] = MakeUniform(glm::vec3(1.0f));
	for (const char* texture : { "ProbeIrradiance", "ProbeDistance" })
	{
		CAPTURE(texture);
		const uint32_t before = stage.Device->GetFailureCount();
		stage.Device->FailTexture(texture);
		for (int i = 0; i < 3; i++)
		{
			stage.Renderer->Render(*stage.World, stage.Camera, 1.0f / 60.0f);
			CHECK(stage.Renderer->GetStatistics().Failed);
		}
		// One attempt, not one a frame.
		CHECK(stage.Device->GetFailureCount() == before + 1);
		CHECK_FALSE(BakeLighting(stage.Device, stage.World, {}, error));
		CHECK(error.find("failed to render") != std::string::npos);
		stage.Device->FailTexture({});
		volume.GetComponent<IrradianceVolumeComponent>().Enabled = false;
		CHECK(Same(stage.Draw(), unlit));
		volume.GetComponent<IrradianceVolumeComponent>().Enabled = true;
		CHECK_FALSE(Same(stage.Draw(), unlit));
		volume.GetComponent<IrradianceVolumeComponent>().Enabled = false;
		stage.Draw();
		volume.GetComponent<IrradianceVolumeComponent>().Enabled = true;
	}
}
