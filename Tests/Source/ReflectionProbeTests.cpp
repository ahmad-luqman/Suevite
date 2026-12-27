#include "TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/ReflectionCubemap.h>
#include <Suevite/Automation/AutomationSession.h>
#include <Suevite/Automation/CommandRegistry.h>
#include <Suevite/Renderer/IrradianceVolumes.h>
#include <Suevite/Renderer/ProbeBaker.h>
#include <Suevite/Renderer/ReflectionBaker.h>
#include <Suevite/Renderer/ReflectionProbes.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace Suevite;
using SueviteTest::TempProject;

namespace {

	Ref<const ReflectionCubemap> MakeCubemap(const glm::vec3& position = glm::vec3(0.0f), float insideShare = 0.0f)
	{
		ReflectionCubemap cubemap;
		cubemap.Position = position;
		cubemap.InsideShare = insideShare;
		cubemap.Texels.resize(ReflectionCubemap::GetTexelCount());
		return CreateRef<const ReflectionCubemap>(std::move(cubemap));
	}

	PlacedReflectionProbe Place(const glm::vec3& halfSize, const glm::vec3& capture = glm::vec3(0.0f), float blend = 0.0f)
	{
		return { 1, 0, glm::mat4(1.0f), halfSize, 1.0f, blend, MakeCubemap(capture) };
	}

	uint32_t Pack(float red, float green, float blue)
	{
		return ReflectionCubemap::PackTexel(glm::packHalf1x16(red), glm::packHalf1x16(green), glm::packHalf1x16(blue));
	}

	bool Contains(const std::string& text, const std::string& part)
	{
		return text.find(part) != std::string::npos;
	}

}

TEST_SUITE("ReflectionProbe")
{
	TEST_CASE("Texels keep light to their precision, and what cannot be kept becomes the nearest that can")
	{
		for (int i = 0; i < 56; i++)
		{
			const float value = 1e-3f * std::pow(1.37f, static_cast<float>(i));
			CAPTURE(value);
			const glm::vec3 read = ReflectionCubemap::UnpackTexel(Pack(value, value * 0.7f, value * 0.4f));
			CHECK(read.r == doctest::Approx(value).epsilon(1.0 / 64));
			CHECK(read.g == doctest::Approx(value * 0.7f).epsilon(1.0 / 64));
			CHECK(read.b == doctest::Approx(value * 0.4f).epsilon(1.0 / 32));
		}
		CHECK(ReflectionCubemap::UnpackTexel(Pack(1.0f, 0.5f, 2.0f)) == glm::vec3(1.0f, 0.5f, 2.0f));
		CHECK(Pack(0.0f, 0.0f, 0.0f) == 0);
		// Rounding carries into the exponent.
		CHECK(ReflectionCubemap::UnpackTexel(Pack(1.999f, 0.0f, 0.0f)).r == 2.0f);
		const float infinite = std::numeric_limits<float>::infinity();
		CHECK(ReflectionCubemap::UnpackTexel(Pack(infinite, 65504.0f, infinite)) == glm::vec3(65024.0f, 65024.0f, 64512.0f));
		CHECK(Pack(-1.0f, -infinite, std::numeric_limits<float>::quiet_NaN()) == 0);
	}

	TEST_CASE("Cubemap files read back as written, and damaged ones are refused with the reason")
	{
		ReflectionCubemap cubemap = *MakeCubemap({ 1.0f, -2.0f, 0.5f }, 0.125f);
		for (size_t i = 0; i < cubemap.Texels.size(); i++)
			cubemap.Texels[i] = Pack(static_cast<float>(i % 101), static_cast<float>(i % 7) * 0.1f, static_cast<float>(i % 13));
		const std::vector<uint8_t> data = cubemap.Serialize();
		CHECK(data.size() == 36 + 4 * 6 * (256 * 256 + 128 * 128 + 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8));
		std::string error;
		const auto read = ReflectionCubemap::Parse(data, error);
		REQUIRE_MESSAGE(read, error);
		CHECK(read->Position == cubemap.Position);
		CHECK(read->InsideShare == 0.125f);
		CHECK_FALSE(read->IsInsideGeometry());
		CHECK(bool(read->Texels == cubemap.Texels));

		const auto refused = [&](size_t offset, const std::vector<uint8_t>& bytes, const char* reason) {
			std::vector<uint8_t> damaged = data;
			std::ranges::copy(bytes, damaged.begin() + static_cast<std::ptrdiff_t>(offset));
			error.clear();
			CHECK_FALSE(ReflectionCubemap::Parse(damaged, error));
			CHECK_MESSAGE(Contains(error, reason), error);
		};
		refused(0, { 'X' }, "not a reflection cubemap file");
		refused(8, { 2 }, "version 2");
		refused(12, { 0, 2 }, "from 512 x 512");
		refused(16, { 9 }, "9 mip levels");
		refused(20, { 0, 0, 0xc0, 0x7f }, "the place");
		refused(24, { 0, 0x50, 0xc3, 0x47 }, "the place");
		refused(32, { 0, 0, 0xc0, 0x7f }, "insides");
		refused(32, { 0, 0, 0, 0x40 }, "insides");
		// Infinity in each of the three.
		refused(36, { 0xc0, 0x07, 0, 0 }, "not finite");
		refused(36, { 0, 0, 0x3e, 0 }, "not finite");
		refused(data.size() - 4, { 0, 0, 0, 0xf8 }, "not finite");
		for (const size_t size : { size_t{ 0 }, size_t{ 35 }, size_t{ 36 }, data.size() - 1 })
			CHECK_FALSE(ReflectionCubemap::Parse(std::span(data).first(size), error));
		CHECK(Contains(error, "bytes instead of"));
		std::vector<uint8_t> longer = data;
		longer.push_back(0);
		CHECK_FALSE(ReflectionCubemap::Parse(longer, error));
		CHECK(ReflectionCubemap::IsCubemapFile("Assets/A.BREFLECTION"));
		CHECK_FALSE(ReflectionCubemap::IsCubemapFile("Assets/A.bprobes"));
	}

	TEST_CASE("The pictures of the six faces look along their axes with right-handed cameras")
	{
		for (uint32_t face = 0; face < ReflectionCubemap::FaceCount; face++)
		{
			CAPTURE(face);
			const glm::mat3 axes = ReflectionBaker::FaceAxes(face);
			CHECK(axes[2][static_cast<glm::length_t>(face / 2)] == (face % 2 == 0 ? 1.0f : -1.0f));
			CHECK(glm::dot(axes[1], axes[2]) == 0.0f);
			// lookAt's right.
			CHECK(glm::cross(axes[2], axes[1]) == axes[0]);
			CHECK(glm::length(axes[0]) == 1.0f);
		}
	}

	TEST_CASE("A surface in the box sees the picture where its ray meets the walls")
	{
		std::vector probes{ Place({ 4.0f, 2.0f, 4.0f }) };
		const auto look = [&](const glm::vec3& position, const glm::vec3& direction, float roughness = 0.0f) {
			const auto lookups = LookUpReflection(probes, position, glm::normalize(direction), roughness);
			REQUIRE(lookups.size() == 1);
			return lookups[0];
		};
		// From the middle a direction is itself.
		CHECK(glm::distance(look({ 0.0f, 0.0f, 0.0f }, { 1.0f, 0.2f, 0.3f }).Direction, glm::normalize(glm::vec3(1.0f, 0.2f, 0.3f))) < 1e-5f);
		// From the floor straight ahead: the wall at x 4, two meters below the middle.
		CHECK(glm::distance(look({ 0.0f, -2.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }).Direction, glm::normalize(glm::vec3(4.0f, -2.0f, 0.0f))) < 1e-5f);
		CHECK(glm::distance(look({ 3.0f, -2.0f, 1.0f }, { -1.0f, 1.0f, 0.0f }).Direction, glm::normalize(glm::vec3(-1.0f, 2.0f, 1.0f))) < 1e-5f);
		// The picture's place moves what is seen, not the walls.
		probes[0] = Place({ 4.0f, 2.0f, 4.0f }, { 2.0f, 1.0f, 0.0f });
		CHECK(glm::distance(look({ 0.0f, -2.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }).Direction, glm::normalize(glm::vec3(2.0f, -3.0f, 0.0f))) < 1e-5f);
		// The box turns with its entity.
		probes[0].Frame = glm::rotate(glm::translate(glm::mat4(1.0f), { 10.0f, 0.0f, 0.0f }), glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		CHECK(glm::distance(look({ 10.0f, -2.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }).Direction, glm::normalize(glm::vec3(2.0f, -3.0f, 0.0f))) < 1e-4f);

		// Rougher is blurrier, but less where the wall is near; fully rough surfaces see all around in any case.
		probes[0] = Place({ 4.0f, 2.0f, 4.0f });
		CHECK(look({ 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, 0.5f).Level == doctest::Approx(2.5f));
		CHECK(look({ 3.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, 0.5f).Level < 1.6f);
		CHECK(look({ 3.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, 1.0f).Level == doctest::Approx(5.0f));
		// Nothing breaks where the ray ends at the picture's place.
		probes[0] = Place({ 4.0f, 2.0f, 4.0f }, { 4.0f, 0.0f, 0.0f });
		CHECK(look({ 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }).Direction == glm::vec3(1.0f, 0.0f, 0.0f));
	}

	TEST_CASE("Probes share a reflection by priority and fade out around their boxes")
	{
		std::vector probes{ Place(glm::vec3(1.0f), glm::vec3(0.0f), 2.0f), Place(glm::vec3(3.0f)) };
		const auto shares = [&](float x) {
			glm::vec2 result(0.0f);
			for (const ReflectionLookup& lookup : LookUpReflection(probes, { x, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, 0.0f))
				result[static_cast<glm::length_t>(lookup.Probe)] = lookup.Share;
			return result;
		};
		CHECK(shares(0.9f) == glm::vec2(1.0f, 0.0f));
		CHECK(shares(2.0f).x == doctest::Approx(0.5f).epsilon(0.01));
		CHECK(shares(2.0f).y == doctest::Approx(0.5f).epsilon(0.01));
		// A box without a blend ends at once, but holds the walls that stand on its sides.
		CHECK(shares(3.0f).y == doctest::Approx(1.0f).epsilon(0.001));
		CHECK(shares(-3.0005f).y == doctest::Approx(1.0f).epsilon(0.001));
		CHECK(shares(3.01f) == glm::vec2(0.0f));

		const auto scene = CreateRef<Scene>();
		const auto add = [&](UUID id, uint32_t priority) {
			Entity entity = scene->CreateEntityWithUUID(id);
			auto& probe = entity.AddComponent<ReflectionProbeComponent>();
			probe.Priority = priority;
			return entity;
		};
		add(30, 0);
		add(20, 0);
		add(40, 5).GetTransform().Scale = { 2.0f, 1.0f, -0.5f };
		add(10, 9).GetComponent<ReflectionProbeComponent>().Enabled = false;
		add(11, 9).GetComponent<ReflectionProbeComponent>().Intensity = -1.0f;
		add(12, 9).GetTransform().Scale = glm::vec3(0.0f);
		add(13, 9);
		const auto placed = CollectReflectionProbes(*scene, [](UUID entity, const ReflectionProbeComponent&) { return entity == 13 ? nullptr : MakeCubemap(); });
		REQUIRE(placed.size() == 3);
		CHECK(placed[0].Entity == 40);
		CHECK(placed[1].Entity == 20);
		CHECK(placed[2].Entity == 30);
		CHECK(glm::distance(placed[0].HalfSize, { 10.0f, 2.0f, 2.5f }) < 1e-4f);
		const AABB bounds = placed[0].GetBounds();
		CHECK(glm::distance(bounds.Max, { 11.0f, 3.0f, 3.5f }) < 1e-4f);
		CHECK(glm::distance(bounds.Min, { -11.0f, -3.0f, -3.5f }) < 1e-4f);
	}

	TEST_CASE("The component refuses values out of range and says when its picture is not the one it wants")
	{
		const auto* info = ComponentRegistry::Find("ReflectionProbe");
		REQUIRE(info);
		Scene scene;
		Entity entity = scene.CreateEntity("Probe");
		std::string error;
		const nlohmann::json values = { { "Enabled", false }, { "Priority", 3 }, { "Size", { 8.0, 3.0, 6.0 } }, { "Offset", { 1.0, -1.0, 2.0 } }, { "Intensity", 1.5 }, { "BlendDistance", 0.5 }, { "Cubemap", "Assets/A.breflection" } };
		REQUIRE_MESSAGE(info->Deserialize(entity, values, error), error);
		CHECK(info->Serialize(entity) == values);
		const std::vector<std::pair<nlohmann::json, std::string>> invalid = {
			{ { { "Size", { 8.0, 0.0, 6.0 } } }, "Size" },
			{ { { "Intensity", 101.0 } }, "Intensity" },
			{ { { "BlendDistance", -1.0 } }, "BlendDistance" },
			{ { { "Offset", { 0.0, 2.0, 0.0 } } }, "along Y" },
			{ { { "Offset", { 5.0, 0.0, 0.0 } } }, "along X" },
		};
		for (const auto& [patch, reason] : invalid)
		{
			CAPTURE(patch.dump());
			CHECK_FALSE(info->Deserialize(entity, patch, error));
			CHECK_MESSAGE(Contains(error, reason), error);
		}

		ReflectionProbeComponent probe;
		probe.Offset = { 1.0f, 0.0f, 0.0f };
		const glm::mat4 world = glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
		CHECK(Contains(DescribeBakeProblem(probe, world, nullptr), "not baked"));
		CHECK(DescribeBakeProblem(probe, world, MakeCubemap({ 2.0f, 0.0f, 0.0f }).get()).empty());
		CHECK(Contains(DescribeBakeProblem(probe, world, MakeCubemap({ 1.0f, 0.0f, 0.0f }).get()), "1.00 m from where"));
		CHECK(Contains(DescribeBakeProblem(probe, world, MakeCubemap({ 2.0f, 0.0f, 0.0f }, 0.5f).get()), "50 percent"));
		// Another box around the same place needs no new picture.
		probe.Size.x = 30.0f;
		CHECK(DescribeBakeProblem(probe, world, MakeCubemap({ 2.0f, 0.0f, 0.0f }).get()).empty());
	}

	TEST_CASE("What carries a probe stays in its bake though it moves, as with volumes")
	{
		Scene scene;
		Entity ship = scene.CreateEntity("Ship");
		ship.AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
		Entity probe = scene.CreateEntity("Probe");
		probe.AddComponent<ReflectionProbeComponent>();
		scene.SetParent(probe, ship, false);
		scene.CreateEntity("Crate").AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
		CHECK(PrepareBakeScene(scene) == 1);
		CHECK(scene.FindEntityByName("Probe"));
		CHECK(scene.FindEntityByName("Ship"));
		CHECK_FALSE(scene.FindEntityByName("Crate"));
	}

	TEST_CASE("lighting.bake writes and assigns the probes' pictures, all kinds or one")
	{
		TempProject project("ReflectionCommands");
		AutomationSession session;
		CommandRegistry commands;
		const auto run = [&](const std::string& command, const nlohmann::json& params = nlohmann::json::object()) { return commands.HandleRequest(session, { { "command", command }, { "params", params } }); };
		session.GetScene()->CreateEntityWithUUID(77, "Volume").AddComponent<IrradianceVolumeComponent>();
		session.GetScene()->CreateEntityWithUUID(78, "Probe").AddComponent<ReflectionProbeComponent>();
		ProbeBakeSettings asked;
		glm::vec3 position(0.0f);
		session.BakeLighting = [&](const Ref<Scene>&, const ProbeBakeSettings& settings, std::string&) -> std::optional<BakedLighting> {
			asked = settings;
			BakedLighting baked;
			baked.Reflections.push_back({ 78, MakeCubemap(position, 0.5f) });
			return baked;
		};
		REQUIRE(run("scene.save", { { "path", "Assets/Scenes/Hall.bscene" } })["ok"].get<bool>());
		CHECK(Contains(run("lighting.info")["result"]["reflectionProbes"][0]["problem"].get<std::string>(), "not baked"));
		nlohmann::json reply = run("lighting.bake", { { "only", "ReflectionProbe" } });
		REQUIRE_MESSAGE(reply["ok"].get<bool>(), reply.dump());
		CHECK_FALSE(asked.IrradianceVolumes);
		CHECK(asked.ReflectionProbes);
		const std::string path = "Assets/Scenes/Hall_Lighting/78.breflection";
		CHECK(reply["result"]["volumes"].empty());
		CHECK(reply["result"]["reflectionProbes"][0]["path"] == path);
		CHECK(reply["result"]["reflectionProbes"][0]["insideGeometry"] == true);
		CHECK(session.GetEditScene()->GetEntityByUUID(78).GetComponent<ReflectionProbeComponent>().Cubemap == path);
		CHECK(session.IsDirty());
		CHECK(Contains(run("lighting.info")["result"]["reflectionProbes"][0]["problem"].get<std::string>(), "inside something"));
		REQUIRE(run("lighting.bake", { { "only", "IrradianceVolume" } })["ok"].get<bool>());
		CHECK(asked.IrradianceVolumes);
		CHECK_FALSE(asked.ReflectionProbes);
		REQUIRE(run("lighting.bake")["ok"].get<bool>());
		CHECK(asked.IrradianceVolumes);
		CHECK(asked.ReflectionProbes);
		CHECK_FALSE(run("lighting.bake", { { "only", "Everything" } })["ok"].get<bool>());

		// Loaded once, again after a bake, and released with the scene that named it.
		const auto loaded = AssetManager::GetReflectionCubemap(path);
		REQUIRE(loaded);
		CHECK(AssetManager::GetReflectionCubemap(path) == loaded);
		position = { 1.0f, 0.0f, 0.0f };
		REQUIRE(run("lighting.bake")["ok"].get<bool>());
		REQUIRE(AssetManager::GetReflectionCubemap(path));
		CHECK(AssetManager::GetReflectionCubemap(path)->Position == position);

		// Validation, and moving the file with its reference.
		REQUIRE(run("scene.save")["ok"].get<bool>());
		CHECK(Contains(run("project.validate").dump(), "1.00 m from where its Offset is now"));
		const nlohmann::json moved = run("asset.move", { { "from", path }, { "to", "Assets/Hall.breflection" } });
		REQUIRE_MESSAGE(moved["ok"].get<bool>(), moved.dump());
		CHECK(session.GetEditScene()->GetEntityByUUID(78).GetComponent<ReflectionProbeComponent>().Cubemap == "Assets/Hall.breflection");
		project.WriteFile("Assets/Hall.breflection", "nonsense");
		CHECK(Contains(run("project.validate").dump(), "not a reflection cubemap file"));
		AssetManager::Reload("Assets/Hall.breflection");
		CHECK_FALSE(AssetManager::GetReflectionCubemap("Assets/Hall.breflection"));
		CHECK(Contains(run("lighting.info")["result"]["reflectionProbes"][0]["problem"].get<std::string>(), "cannot be loaded: not a reflection cubemap file"));
	}
}
