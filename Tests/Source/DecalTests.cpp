#include "TestUtils.h"

#include <Suevite/Asset/TextureCompression.h>
#include <Suevite/Renderer/Decals.h>
#include <Suevite/Renderer/LightClusters.h>
#include <Suevite/Renderer/RenderMath.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace Suevite;

namespace {

	Ref<TextureSource> MakePicture(uint32_t width, uint32_t height, const std::vector<uint8_t>& texels)
	{
		auto picture = CreateRef<TextureSource>();
		picture->Width = width;
		picture->Height = height;
		// The given texels over and over.
		for (size_t i = 0; i < size_t{ width } * height * 4; i++)
			picture->Pixels.push_back(texels[i % texels.size()]);
		return picture;
	}
	Ref<TextureSource> NoTextures(const std::string&)
	{
		return nullptr;
	}

	Entity AddDecal(Scene& scene, uint64_t id, const glm::vec3& position, uint32_t priority = 0)
	{
		Entity entity = scene.CreateEntityWithUUID(id, "Decal");
		entity.GetTransform().Translation = position;
		entity.AddComponent<DecalComponent>().Priority = priority;
		return entity;
	}

	const Frustum& Everywhere()
	{
		static const Frustum s_Frustum(glm::ortho(-1000.0f, 1000.0f, -1000.0f, 1000.0f, -1000.0f, 1000.0f));
		return s_Frustum;
	}

}

TEST_SUITE("Decal")
{
	TEST_CASE("Values out of range are refused with the field's name")
	{
		Scene scene;
		Entity entity = scene.CreateEntity("Decal");
		std::string error;
		REQUIRE(ComponentRegistry::AddOrPatch(entity, "Decal", { { "Size", { 2, 1, 0.5 } }, { "MaxAngle", 90 } }, error));
		const std::vector<std::pair<const char*, nlohmann::json>> wrong = {
			{ "Size", { 1, 0, 1 } },
			{ "AlbedoColor", { 1, 2, 1 } },
			{ "Opacity", 1.5 },
			{ "Metallic", -1 },
			{ "Roughness", 2 },
			{ "EmissiveColor", { -1, 0, 0 } },
			{ "EmissiveIntensity", -1 },
			{ "AlbedoStrength", 2 },
			{ "NormalStrength", -0.5 },
			{ "SurfaceStrength", 2 },
			{ "MaxAngle", 0 },
			{ "DrawDistance", -1 },
		};
		for (const auto& [field, value] : wrong)
		{
			CAPTURE(field);
			error.clear();
			CHECK_FALSE(ComponentRegistry::AddOrPatch(entity, "Decal", { { field, value } }, error));
			CHECK(error.find(field) != std::string::npos);
		}
		CHECK(entity.GetComponent<DecalComponent>().Size == glm::vec3(2.0f, 1.0f, 0.5f));
		DecalComponent decal;
		CHECK(ValidateDecal(decal).empty());
		decal.Opacity = std::numeric_limits<float>::quiet_NaN();
		CHECK_FALSE(ValidateDecal(decal).empty());
	}

	TEST_CASE("The picture lies on the box as seen along the projection, stretched by the entity's scale")
	{
		Scene scene;
		Entity entity = AddDecal(scene, 1, { 5.0f, 1.0f, -2.0f });
		entity.GetComponent<DecalComponent>().Size = { 2.0f, 4.0f, 1.0f };
		entity.GetTransform().Scale = { 1.0f, 0.5f, 3.0f };
		auto decals = CollectDecals(scene, NoTextures);
		REQUIRE(decals.size() == 1);
		const auto look = [&](const glm::vec3& offset, const glm::vec3& normal = { 0.0f, 0.0f, 1.0f }) { return LookUpDecal(decals[0].Data, entity.GetTransform().Translation + offset, normal); };
		// Looking along -Z, +X is right and +Y up; pictures start at the top left.
		const DecalLookup corner = look({ -0.99f, 0.99f, 1.4f });
		CHECK(corner.UV.x == doctest::Approx(0.005f).epsilon(0.01));
		CHECK(corner.UV.y == doctest::Approx(0.005f).epsilon(0.01));
		CHECK(corner.Share == 1.0f);
		CHECK(look({ 0.5f, -0.5f, 0.0f }).UV.x == doctest::Approx(0.75f));
		CHECK(look({ 0.5f, -0.5f, 0.0f }).UV.y == doctest::Approx(0.75f));
		CHECK(look({ 1.01f, 0.0f, 0.0f }).Share == 0.0f);
		CHECK(look({ 0.0f, 1.01f, 0.0f }).Share == 0.0f);
		CHECK(look({ 0.0f, 0.0f, 1.51f }).Share == 0.0f);

		// Turned to project down, the picture's top points to -Z.
		entity.GetTransform().SetRotationEuler(glm::radians(glm::vec3(-90.0f, 0.0f, 0.0f)));
		entity.GetTransform().Scale = glm::vec3(1.0f);
		decals = CollectDecals(scene, NoTextures);
		const DecalLookup floor = look({ 0.5f, 0.0f, -1.0f }, { 0.0f, 1.0f, 0.0f });
		CHECK(floor.UV.x == doctest::Approx(0.75f));
		CHECK(floor.UV.y == doctest::Approx(0.25f));
		CHECK(floor.Share == doctest::Approx(1.0f));
		CHECK(look(glm::vec3(0.0f), { 0.0f, -1.0f, 0.0f }).Share == 0.0f);
	}

	TEST_CASE("It fades by angle and by distance")
	{
		Scene scene;
		Entity entity = AddDecal(scene, 1, glm::vec3(0.0f));
		auto& component = entity.GetComponent<DecalComponent>();
		component.MaxAngle = 80.0f;
		component.Opacity = 0.5f;
		component.DrawDistance = 10.0f;
		const auto decals = CollectDecals(scene, NoTextures);
		REQUIRE(decals.size() == 1);
		const auto at = [&](float degrees) { return LookUpDecal(decals[0].Data, glm::vec3(0.0f), { std::sin(glm::radians(degrees)), 0.0f, std::cos(glm::radians(degrees)) }).Share; };
		CHECK(at(0.0f) == doctest::Approx(0.5f));
		CHECK(at(59.0f) == doctest::Approx(0.5f));
		CHECK(at(70.0f) > 0.1f);
		CHECK(at(70.0f) < 0.4f);
		CHECK(at(81.0f) == 0.0f);
		CHECK(at(180.0f) == 0.0f);

		const auto fade = [&](float distance) {
			const DecalSelection selection = SelectDecals(decals, Everywhere(), { 0.0f, 0.0f, distance });
			return selection.Selected.empty() ? 0.0f : selection.Fades.at(0);
		};
		CHECK(fade(1.0f) == 1.0f);
		CHECK(fade(8.0f) == doctest::Approx(1.0f));
		CHECK(fade(9.0f) == doctest::Approx(0.5f));
		CHECK(fade(10.0f) == 0.0f);
	}

	TEST_CASE("Decals are drawn by priority, and what cannot show is left out")
	{
		Scene scene;
		AddDecal(scene, 5, glm::vec3(0.0f), 1);
		AddDecal(scene, 9, glm::vec3(0.0f));
		AddDecal(scene, 3, glm::vec3(0.0f));
		AddDecal(scene, 10, glm::vec3(0.0f)).GetComponent<DecalComponent>().Enabled = false;
		AddDecal(scene, 11, glm::vec3(0.0f)).GetComponent<DecalComponent>().Opacity = 0.0f;
		AddDecal(scene, 12, glm::vec3(0.0f)).GetTransform().Scale = { 1.0f, 0.0f, 1.0f };
		// Written past the registry's checks.
		AddDecal(scene, 13, glm::vec3(0.0f)).GetComponent<DecalComponent>().MaxAngle = -5.0f;
		AddDecal(scene, 14, glm::vec3(0.0f)).GetComponent<DecalComponent>().AlbedoMap = "missing.png";
		AddDecal(scene, 15, glm::vec3(0.0f), 2).GetComponent<DecalComponent>().NormalMap = "missing.png";
		std::vector<uint64_t> order;
		for (const PlacedDecal& decal : CollectDecals(scene, NoTextures))
			order.push_back(decal.Entity);
		CHECK(order == std::vector<uint64_t>{ 3, 9, 5, 15 });
	}

	TEST_CASE("Past the limit, priority counts first and then how large a decal looks")
	{
		Scene scene;
		AddDecal(scene, 1, { 0.0f, 0.0f, -50.0f }, 1);
		AddDecal(scene, 2, { 0.0f, 0.0f, -10.0f });
		AddDecal(scene, 3, { 0.0f, 0.0f, -30.0f });
		AddDecal(scene, 4, { 0.0f, 0.0f, -20.0f });
		AddDecal(scene, 5, { 0.0f, 0.0f, 20.0f }); // Behind.
		const auto decals = CollectDecals(scene, NoTextures);
		const Frustum frustum(glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f));
		const auto pick = [&](uint32_t limit, uint32_t skipped) {
			const DecalSelection selection = SelectDecals(decals, frustum, glm::vec3(0.0f), limit);
			CHECK(selection.Skipped == skipped);
			CHECK(selection.Fades.size() == selection.Selected.size());
			std::vector<uint64_t> ids;
			ids.reserve(selection.Selected.size());
			for (const uint32_t index : selection.Selected)
				ids.push_back(decals[index].Entity);
			return ids;
		};
		CHECK(pick(10, 0) == std::vector<uint64_t>{ 2, 3, 4, 1 });
		CHECK(pick(3, 1) == std::vector<uint64_t>{ 2, 4, 1 });
		CHECK(pick(1, 3) == std::vector<uint64_t>{ 1 });
	}

	TEST_CASE("The clusters' test keeps every cell that has a point of the box")
	{
		const glm::mat4 view(1.0f), projection = glm::perspective(glm::radians(60.0f), 1.5f, 0.1f, 50.0f);
		const glm::vec4 depths = LightClusterDepths(0.1f, 50.0f, false);
		Scene scene;
		Entity entity = AddDecal(scene, 1, { 1.0f, 0.5f, -6.0f });
		entity.GetComponent<DecalComponent>().Size = { 3.0f, 0.4f, 1.0f };
		entity.GetTransform().SetRotationEuler(glm::radians(glm::vec3(20.0f, 50.0f, 35.0f)));
		const GpuDecal data = CollectDecals(scene, NoTextures).at(0).Data;
		uint32_t kept = 0;
		for (uint32_t cell = 0; cell < LightClusterCount; cell++)
		{
			const glm::uvec3 place(cell % LightClusterDimensions.x, cell / LightClusterDimensions.x % LightClusterDimensions.y, cell / (LightClusterDimensions.x * LightClusterDimensions.y));
			kept += DecalIntersects(LightClusterPlanes(view, projection, depths, place), data) ? 1 : 0;
		}
		for (int x = -4; x <= 4; x++)
			for (int y = -4; y <= 4; y++)
				for (int z = -4; z <= 4; z++)
				{
					const glm::vec3 point = glm::vec3(data.Center) + (glm::vec3(data.Axes[0]) * static_cast<float>(x) + glm::vec3(data.Axes[1]) * static_cast<float>(y) + glm::vec3(data.Axes[2]) * static_cast<float>(z)) * 0.2499f;
					const glm::vec4 clip = projection * glm::vec4(point, 1.0f);
					const glm::vec2 uv(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
					const glm::uvec3 place(glm::uvec2(uv * glm::vec2(LightClusterDimensions)), LightClusterSlice(depths, -point.z));
					REQUIRE(DecalIntersects(LightClusterPlanes(view, projection, depths, place), data));
				}
		// A sphere around it would keep many more.
		CHECK(kept < LightClusterCount / 20);
	}

	TEST_CASE("Layers are as large as the largest picture, within the memory limit")
	{
		CHECK(DecalTextures::GetLayerSize(1, 200) == 256);
		CHECK(DecalTextures::GetLayerSize(1, 1) == 16);
		CHECK(DecalTextures::GetLayerSize(1, 4096) == 1024);
		CHECK(DecalTextures::GetLayerSize(16, 1024) == 1024);
		CHECK(DecalTextures::GetLayerSize(17, 1024) == 512);
		CHECK(DecalTextures::GetLayerSize(256, 1024) == 256);
		CHECK(DecalTextures::GetLayerCount(5) == 8);
		CHECK(DecalTextures::GetLayerCount(5000) == 256);
	}

	TEST_CASE("Pictures are resized with colors that ignore what is transparent")
	{
		std::string error;
		// The same size: as it is, but multiplied by alpha.
		const auto same = DecalTextures::BuildMips(*MakePicture(16, 16, { 200, 100, 50, 255, 255, 255, 255, 0 }), true, 16, error);
		REQUIRE(same.size() == 5);
		CHECK(same[0].size() == 16 * 16 * 4);
		CHECK(std::vector<uint8_t>(same[0].begin(), same[0].begin() + 8) == std::vector<uint8_t>{ 200, 100, 50, 255, 0, 0, 0, 0 });
		// Half covered: half the light of the opaque color, no white.
		const std::vector<uint8_t>& last = same.back();
		REQUIRE(last.size() == 4);
		CHECK(std::abs(last[0] - 146) <= 2); // 200 in sRGB is 0.578; half of it is 146.
		CHECK(std::abs(last[3] - 128) <= 1);

		// Wide, tall, larger and smaller pictures keep a constant color to their edges.
		for (const glm::uvec2 size : { glm::uvec2(64, 3), { 5, 90 }, { 1, 1 }, { 130, 130 } })
		{
			CAPTURE(size.x);
			for (const bool color : { false, true })
				for (const auto& mip : DecalTextures::BuildMips(*MakePicture(size.x, size.y, { 90, 160, 30, 255 }), color, 32, error))
					for (size_t i = 0; i < mip.size(); i += 4)
						REQUIRE((std::abs(mip[i] - 90) <= 1 && std::abs(mip[i + 1] - 160) <= 1 && std::abs(mip[i + 2] - 30) <= 1 && mip[i + 3] == 255));
		}
		// Data is averaged as it is, whatever its alpha.
		const auto data = DecalTextures::BuildMips(*MakePicture(16, 16, { 0, 0, 0, 0, 200, 200, 200, 0 }), false, 16, error);
		CHECK(std::abs(data.back()[0] - 100) <= 1);
		CHECK(error.empty());

		auto hdr = MakePicture(4, 4, { 0 });
		hdr->Format = TextureFormat::RGBA32F;
		CHECK(DecalTextures::BuildMips(*hdr, true, 16, error).empty());
		CHECK(error.find("HDR") != std::string::npos);
	}

	TEST_CASE("BC7 pictures are read from the level that is large enough")
	{
		std::vector<uint8_t> file;
		std::string error;
		REQUIRE_MESSAGE(TextureCompression::EncodeKTX2(*MakePicture(128, 64, { 90, 160, 30, 255 }), true, file, error), error);
		const Ref<TextureSource> picture = TextureCompression::LoadKTX2(file.data(), file.size(), error);
		REQUIRE_MESSAGE(picture, error);
		REQUIRE(picture->MipOffsets.size() > 2);
		// Other levels than the one that is read (64x32 for 32) get other colors.
		const Ref<TextureSource> other = [&] {
			REQUIRE(TextureCompression::EncodeKTX2(*MakePicture(128, 64, { 250, 10, 200, 255 }), true, file, error));
			return TextureCompression::LoadKTX2(file.data(), file.size(), error);
		}();
		REQUIRE(other);
		REQUIRE(other->MipOffsets == picture->MipOffsets);
		std::copy_n(picture->Pixels.begin() + static_cast<std::ptrdiff_t>(picture->MipOffsets[1]), picture->MipOffsets[2] - picture->MipOffsets[1], other->Pixels.begin() + static_cast<std::ptrdiff_t>(other->MipOffsets[1]));
		const auto mips = DecalTextures::BuildMips(*other, true, 32, error);
		REQUIRE_MESSAGE(mips.size() == 6, error);
		for (size_t i = 0; i < mips[0].size(); i += 4)
			REQUIRE((std::abs(mips[0][i] - 90) <= 4 && std::abs(mips[0][i + 1] - 160) <= 4 && std::abs(mips[0][i + 2] - 30) <= 4 && mips[0][i + 3] >= 254));

		TextureSource broken;
		broken.Format = TextureFormat::BC7;
		broken.Width = broken.Height = 16;
		CHECK(DecalTextures::BuildMips(broken, true, 16, error).empty());
		CHECK(error.find("BC7") != std::string::npos);
	}
}
