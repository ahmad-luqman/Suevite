#include "TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/IrradianceProbes.h>
#include <Suevite/Automation/AutomationSession.h>
#include <Suevite/Automation/CommandRegistry.h>
#include <Suevite/Project/ProjectValidator.h>
#include <Suevite/Renderer/IrradianceVolumes.h>
#include <Suevite/Renderer/ProbeBaker.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace Suevite;
using SueviteTest::TempProject;

namespace {

	IrradianceProbes MakeProbes(const glm::uvec3& counts, const glm::vec3& size)
	{
		IrradianceProbes probes;
		probes.Counts = counts;
		probes.Size = size;
		probes.Allocate();
		return probes;
	}

	// The same light from everywhere.
	void SetLight(IrradianceProbes& probes, uint32_t probe, const glm::vec3& light)
	{
		for (uint32_t i = 0; i < IrradianceProbes::IrradianceValues; i++)
			probes.Irradiance[size_t{ probe } * IrradianceProbes::IrradianceValues + i] = glm::packHalf1x16(light[static_cast<glm::length_t>(i % 3)]);
	}

	glm::vec3 GetLight(const IrradianceProbes& probes, uint32_t probe, uint32_t texel)
	{
		const uint16_t* values = &probes.Irradiance[size_t{ probe } * IrradianceProbes::IrradianceValues + size_t{ texel } * 3];
		return { glm::unpackHalf1x16(values[0]), glm::unpackHalf1x16(values[1]), glm::unpackHalf1x16(values[2]) };
	}

	PlacedIrradianceVolume Place(IrradianceProbes probes, UUID id = 1, uint32_t priority = 0, float blend = 0.0f)
	{
		return { id, priority, glm::mat4(1.0f), 1.0f, blend, CreateRef<const IrradianceProbes>(std::move(probes)) };
	}

	glm::vec3 SampleDirection(uint32_t i)
	{
		using namespace ProbeCapture;
		return glm::normalize(PixelRay(i / (FaceSize * FaceSize), i % FaceSize, i / FaceSize % FaceSize));
	}

	bool Near(const glm::vec3& a, const glm::vec3& b, float tolerance)
	{
		return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3(tolerance)));
	}

	bool Contains(const std::string& text, const std::string& part)
	{
		return text.find(part) != std::string::npos;
	}

}

TEST_SUITE("IrradianceVolume")
{
	TEST_CASE("Octahedral maps hold every direction once and continue across their edges")
	{
		for (uint32_t i = 0; i < ProbeCapture::SampleCount; i += 7)
		{
			const glm::vec3 direction = SampleDirection(i);
			const glm::vec2 point = Octahedral::Encode(direction);
			CHECK(std::max(std::abs(point.x), std::abs(point.y)) <= 1.0f);
			CHECK(glm::distance(Octahedral::Decode(point), direction) < 1e-5f);
		}
		for (const uint32_t size : { IrradianceProbes::IrradianceTexels, IrradianceProbes::DistanceTexels })
		{
			CAPTURE(size);
			const int last = static_cast<int>(size) - 1;
			const auto direction = [&](const glm::uvec2& texel) { return Octahedral::TexelDirection(texel.x, texel.y, size); };
			// How far neighbors inside the map are apart at most.
			float widest = 0.0f;
			for (uint32_t y = 0; y < size; y++)
				for (uint32_t x = 0; x + 1 < size; x++)
					widest = std::max(widest, glm::distance(direction({ x, y }), direction({ x + 1, y })));
			for (int i = 0; i <= last; i++)
			{
				CHECK(glm::distance(direction(Octahedral::WrapTexel(-1, i, size)), direction({ 0, i })) <= widest);
				CHECK(glm::distance(direction(Octahedral::WrapTexel(last + 1, i, size)), direction({ last, i })) <= widest);
				CHECK(glm::distance(direction(Octahedral::WrapTexel(i, -1, size)), direction({ i, 0 })) <= widest);
				CHECK(glm::distance(direction(Octahedral::WrapTexel(i, last + 1, size)), direction({ i, last })) <= widest);
			}
			// All four corners are the direction (0, 0, -1).
			CHECK(Octahedral::WrapTexel(-1, -1, size) == glm::uvec2(last, last));
			CHECK(Octahedral::WrapTexel(last + 1, -1, size) == glm::uvec2(0, last));
			CHECK(Octahedral::WrapTexel(2, 1, size) == glm::uvec2(2, 1));
		}
	}

	TEST_CASE("Probe files read back as written, and damaged ones are refused with the reason")
	{
		IrradianceProbes probes = MakeProbes({ 3, 1, 2 }, { 4.0f, 2.5f, 1.0f });
		for (size_t i = 0; i < probes.Irradiance.size(); i++)
			probes.Irradiance[i] = static_cast<uint16_t>(i * 31 % 0x7c00);
		for (size_t i = 0; i < probes.Distance.size(); i++)
			probes.Distance[i] = static_cast<uint16_t>(i * 257);
		probes.Valid[4] = 0;
		const std::vector<uint8_t> data = probes.Serialize();
		std::string error;
		const auto read = IrradianceProbes::Parse(data, error);
		REQUIRE_MESSAGE(read, error);
		CHECK(read->Counts == probes.Counts);
		CHECK(read->Size == probes.Size);
		CHECK(bool(read->Valid == probes.Valid));
		CHECK(bool(read->Irradiance == probes.Irradiance));
		CHECK(bool(read->Distance == probes.Distance));
		CHECK(read->GetInvalidCount() == 1);

		const auto refused = [&](size_t offset, std::vector<uint8_t> bytes, const char* reason) {
			std::vector<uint8_t> damaged = data;
			std::ranges::copy(bytes, damaged.begin() + static_cast<std::ptrdiff_t>(offset));
			error.clear();
			CHECK_FALSE(IrradianceProbes::Parse(damaged, error));
			CHECK_MESSAGE(Contains(error, reason), error);
		};
		refused(0, { 'X' }, "not a light probe file");
		refused(8, { 2 }, "version 2");
		refused(12, { 0 }, "0 probes along X");
		refused(16, { 129 }, "129 probes along Y");
		refused(12, { 128, 0, 0, 0, 128 }, "at most 8192");
		refused(24, { 0, 0, 0xc0, 0x7f }, "a size of nan");
		refused(28, { 0, 0, 0, 0x80 }, "above 0");
		// Larger than the file: refused before anything is allocated for it.
		refused(20, { 100 }, "bytes instead of");
		refused(36, { 2 }, "neither valid nor invalid");
		refused(36 + 6, { 0x00, 0x7c }, "not finite");
		refused(36 + 6, { 0x01, 0x80 }, "negative");
		for (const size_t size : { size_t{ 0 }, size_t{ 35 }, size_t{ 36 }, data.size() - 1 })
			CHECK_FALSE(IrradianceProbes::Parse(std::span(data).first(size), error));
		std::vector<uint8_t> longer = data;
		longer.push_back(0);
		CHECK_FALSE(IrradianceProbes::Parse(longer, error));
		CHECK(IrradianceProbes::IsProbesFile("Assets/A.BPROBES"));
		CHECK_FALSE(IrradianceProbes::IsProbesFile("Assets/A.bmask"));
	}

	TEST_CASE("A probe's pictures become the light on a surface facing each way, and how far it can see")
	{
		using namespace ProbeCapture;
		IrradianceProbes probes = MakeProbes({ 2, 1, 1 }, { 4.0f, 2.0f, 2.0f });
		const float limit = probes.GetDistanceLimit();
		std::vector<Sample> samples(SampleCount);
		// Light from a direction as bright as 1 + its height: over pi, a surface gets 1 + 2/3 of its normal's height.
		for (uint32_t i = 0; i < SampleCount; i++)
			samples[i] = { glm::vec3(1.0f + SampleDirection(i).y, 0.5f, 0.0f), 1.5f, false };
		ProbeCapture::Project(samples, probes, 1);
		CHECK(probes.Valid[1] == 1);
		for (uint32_t texel = 0; texel < IrradianceProbes::IrradianceTexels * IrradianceProbes::IrradianceTexels; texel++)
		{
			const glm::vec3 normal = Octahedral::TexelDirection(texel % IrradianceProbes::IrradianceTexels, texel / IrradianceProbes::IrradianceTexels, IrradianceProbes::IrradianceTexels);
			CHECK(Near(GetLight(probes, 1, texel), { 1.0f + normal.y * 2.0f / 3.0f, 0.5f, 0.0f }, 0.004f));
			// The other probe's are its own.
			CHECK(GetLight(probes, 0, texel) == glm::vec3(0.0f));
		}
		const uint16_t* distance = &probes.Distance[IrradianceProbes::DistanceValues];
		CHECK(distance[0] / 65535.0f == doctest::Approx(1.5f / limit).epsilon(0.001));
		CHECK(distance[1] / 65535.0f == doctest::Approx(1.5f / limit * 1.5f / limit).epsilon(0.001));

		// The sky is out of reach, and what is no number or endless spoils nothing.
		for (Sample& sample : samples)
			sample = { glm::vec3(1.0f), std::numeric_limits<float>::infinity(), false };
		samples[5].Radiance = glm::vec3(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -5.0f);
		ProbeCapture::Project(samples, probes, 0);
		for (uint32_t texel = 0; texel < IrradianceProbes::IrradianceTexels * IrradianceProbes::IrradianceTexels; texel++)
			CHECK(Near(GetLight(probes, 0, texel), glm::vec3(1.0f), 0.01f));
		CHECK(probes.Distance[0] == UINT16_MAX);

		// Up to a quarter of what it sees may be the inside of things, which count as closer.
		const auto seeInside = [&](float height) {
			for (uint32_t i = 0; i < SampleCount; i++)
				samples[i] = { glm::vec3(0.0f), 1.0f, SampleDirection(i).y < height };
			ProbeCapture::Project(samples, probes, 0);
			return probes.Valid[0];
		};
		CHECK(seeInside(-0.55f) == 1);
		CHECK(seeInside(-0.45f) == 0);
		CHECK(seeInside(2.0f) == 0);
		CHECK(probes.Distance[0] / 65535.0f == doctest::Approx(0.2f / limit).epsilon(0.002));
	}

	TEST_CASE("Probes inside geometry take the light of the closest others")
	{
		IrradianceProbes probes = MakeProbes({ 5, 1, 2 }, { 5.0f, 1.0f, 2.0f });
		std::fill(probes.Valid.begin(), probes.Valid.end(), uint8_t{ 0 });
		probes.Valid[0] = probes.Valid[2] = 1;
		SetLight(probes, 0, glm::vec3(1.0f));
		SetLight(probes, 2, glm::vec3(3.0f));
		probes.Distance[IrradianceProbes::DistanceValues] = 7;
		ProbeCapture::FillInvalid(probes);
		CHECK(GetLight(probes, 0, 0).x == 1.0f);
		CHECK(GetLight(probes, 1, 0).x == 2.0f);
		CHECK(GetLight(probes, 3, 11).x == 3.0f);
		CHECK(GetLight(probes, 4, 0).x == 3.0f);
		CHECK(GetLight(probes, 5, 0).x == 1.0f);
		CHECK(GetLight(probes, 6, 0).x == 2.0f);
		// They stay invalid, and nothing is hidden from them.
		CHECK(probes.GetInvalidCount() == 8);
		CHECK(probes.Distance[IrradianceProbes::DistanceValues] == UINT16_MAX);
		// None to take from: it ends, dark.
		IrradianceProbes buried = MakeProbes({ 2, 2, 2 }, glm::vec3(1.0f));
		std::fill(buried.Valid.begin(), buried.Valid.end(), uint8_t{ 0 });
		ProbeCapture::FillInvalid(buried);
		CHECK(GetLight(buried, 3, 0) == glm::vec3(0.0f));
	}

	TEST_CASE("Light blends between probes, holds to the box's sides and fades outside it")
	{
		// Probes at x -1.5, -0.5, 0.5 and 1.5.
		IrradianceProbes probes = MakeProbes({ 4, 1, 1 }, { 4.0f, 2.0f, 2.0f });
		for (uint32_t probe = 0; probe < 4; probe++)
			SetLight(probes, probe, glm::vec3(static_cast<float>(probe + 1)));
		std::vector volumes{ Place(probes, 1, 0, 0.5f) };
		const glm::vec3 up(0.0f, 1.0f, 0.0f);
		// Along the row and facing across it, both probes count by distance alone.
		const auto at = [&](const glm::vec3& position) { return SampleIrradiance(volumes, position, glm::vec3(0.0f), up); };
		CHECK(Near(at({ -0.5f, 0.0f, 0.0f }), glm::vec3(2.0f), 0.01f));
		CHECK(Near(at({ 0.0f, 0.0f, 0.0f }), glm::vec3(2.5f), 0.01f));
		CHECK(Near(at({ 1.99f, 0.0f, 0.0f }), glm::vec3(4.0f), 0.01f));
		CHECK(at({ 1.99f, 0.0f, 0.0f }).a == 1.0f);
		CHECK(at({ 2.25f, 0.0f, 0.0f }).a == doctest::Approx(0.5f).epsilon(0.01));
		CHECK(at({ 2.25f, 0.0f, 0.0f }).x == doctest::Approx(2.0f).epsilon(0.01));
		CHECK(at({ 2.6f, 0.0f, 0.0f }) == glm::vec4(0.0f));
		CHECK(at({ 0.0f, 1.6f, 0.0f }) == glm::vec4(0.0f));
		volumes[0].Intensity = 2.0f;
		CHECK(Near(at({ -0.5f, 0.0f, 0.0f }), glm::vec3(4.0f), 0.02f));
		volumes[0].Intensity = 1.0f;

		// A probe inside geometry says nothing while there is another.
		probes.Valid[1] = 0;
		volumes[0] = Place(probes);
		CHECK(Near(at({ -0.4f, 0.0f, 0.0f }), glm::vec3(3.0f), 0.01f));

		// The box turns with its entity: what was along x is along -z.
		volumes[0].Frame = glm::rotate(glm::translate(glm::mat4(1.0f), { 10.0f, 0.0f, 0.0f }), glm::half_pi<float>(), up);
		CHECK(Near(at({ 10.0f, 0.0f, -1.5f }), glm::vec3(4.0f), 0.01f));
		CHECK(Near(at({ 10.0f, 0.0f, 1.5f }), glm::vec3(1.0f), 0.01f));
		CHECK(at({ 11.5f, 0.0f, 0.0f }).a == 0.0f);
	}

	TEST_CASE("A surface takes its light from its own side's probes and not through a wall")
	{
		// A lit probe at x -1 sees a wall at x 0 all around, a dark one at x 1 too.
		IrradianceProbes probes = MakeProbes({ 2, 1, 1 }, { 4.0f, 2.0f, 2.0f });
		SetLight(probes, 0, glm::vec3(1.0f));
		const float wall = 1.0f / probes.GetDistanceLimit();
		for (size_t i = 0; i < probes.Distance.size(); i += 2)
		{
			probes.Distance[i] = static_cast<uint16_t>(wall * 65535.0f);
			probes.Distance[i + 1] = static_cast<uint16_t>(wall * wall * 65535.0f);
		}
		const std::vector volumes{ Place(probes) };
		// Just off the wall, trilinear blending alone would give both sides half the light.
		CHECK(SampleIrradiance(volumes, { 0.05f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }).x < 0.02f);
		CHECK(SampleIrradiance(volumes, { -0.05f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f }).x > 0.98f);
	}

	TEST_CASE("Volumes apply by priority, then by the lowest ID, each where the ones before leave room")
	{
		const auto scene = CreateRef<Scene>();
		const auto add = [&](UUID id, uint32_t priority) {
			Entity entity = scene->CreateEntityWithUUID(id);
			auto& volume = entity.AddComponent<IrradianceVolumeComponent>();
			volume.Priority = priority;
			volume.Probes = std::to_string(static_cast<uint64_t>(id));
			volume.BlendDistance = 1.0f;
			return entity;
		};
		add(30, 0);
		add(20, 0);
		add(40, 5);
		Entity off = add(10, 9);
		off.GetComponent<IrradianceVolumeComponent>().Enabled = false;
		Entity invalid = add(11, 9);
		invalid.GetComponent<IrradianceVolumeComponent>().Spacing = 0.0f;
		Entity flat = add(12, 9);
		flat.GetTransform().Scale = glm::vec3(0.0f);
		add(13, 9).GetComponent<IrradianceVolumeComponent>().Probes = "missing";
		const auto resolve = [](UUID entity, const IrradianceVolumeComponent& volume) -> Ref<const IrradianceProbes> {
			if (volume.Probes == "missing")
				return nullptr;
			IrradianceProbes probes = MakeProbes({ 1, 1, 1 }, glm::vec3(2.0f));
			SetLight(probes, 0, glm::vec3(static_cast<float>(entity)));
			return CreateRef<const IrradianceProbes>(std::move(probes));
		};
		std::vector<PlacedIrradianceVolume> volumes = CollectIrradianceVolumes(*scene, resolve);
		REQUIRE(volumes.size() == 3);
		CHECK(volumes[0].Entity == 40);
		CHECK(volumes[1].Entity == 20);
		CHECK(volumes[2].Entity == 30);
		CHECK(SampleIrradiance(volumes, glm::vec3(0.0f), glm::vec3(0.0f), { 0.0f, 1.0f, 0.0f }).x == 40.0f);

		// Half in the fade of the first, whole in the second.
		volumes[1].Frame[3].x = 2.0f;
		const glm::vec4 blended = SampleIrradiance(std::span(volumes).first(2), { 1.5f, 0.0f, 0.0f }, glm::vec3(0.0f), { 0.0f, 1.0f, 0.0f });
		CHECK(blended.a == doctest::Approx(1.0f));
		CHECK(blended.x == doctest::Approx(30.0f).epsilon(0.01));
		const AABB bounds = volumes[1].GetBounds();
		CHECK(Near(bounds.Min, { 0.0f, -2.0f, -2.0f }, 1e-4f));
		CHECK(Near(bounds.Max, { 4.0f, 2.0f, 2.0f }, 1e-4f));
	}

	TEST_CASE("A volume's probes follow its size, scale and spacing, and it says when its light no longer fits")
	{
		IrradianceVolumeComponent volume;
		volume.Size = { 10.0f, 4.0f, 0.5f };
		volume.Spacing = 2.0f;
		ProbeGrid grid = GetProbeGrid(volume, glm::mat4(1.0f));
		CHECK(grid.Counts == glm::uvec3(5, 2, 1));
		grid = GetProbeGrid(volume, glm::scale(glm::mat4(1.0f), { 1.1f, 1.0f, 2.0f }));
		CHECK(grid.Counts == glm::uvec3(6, 2, 1));
		CHECK(Near(grid.Size, { 11.0f, 4.0f, 1.0f }, 1e-5f));
		// Too many to count stays a number that is refused.
		volume.Size = glm::vec3(1e4f);
		volume.Spacing = 0.1f;
		CHECK_FALSE(IrradianceProbes::ValidateGrid(GetProbeGrid(volume, glm::scale(glm::mat4(1.0f), glm::vec3(1e30f))).Counts, glm::vec3(1.0f)).empty());

		volume = {};
		CHECK(Contains(DescribeBakeProblem(volume, glm::mat4(1.0f), nullptr), "not baked"));
		const IrradianceProbes probes = MakeProbes({ 5, 2, 5 }, volume.Size);
		const glm::mat4 moved = glm::rotate(glm::translate(glm::mat4(1.0f), { 5.0f, 6.0f, 7.0f }), 0.7f, glm::normalize(glm::vec3(1.0f)));
		CHECK(DescribeBakeProblem(volume, moved, &probes).empty());
		CHECK(Contains(DescribeBakeProblem(volume, glm::scale(moved, glm::vec3(1.01f)), &probes), "lighting.bake again"));
		volume.Spacing = 1.0f;
		CHECK(Contains(DescribeBakeProblem(volume, moved, &probes), "10x4x10"));

		// The frame keeps place and rotation, not scale.
		const auto frame = GetVolumeFrame(glm::scale(moved, { 2.0f, 3.0f, 0.5f }));
		REQUIRE(frame);
		for (glm::length_t column = 0; column < 4; column++)
			CHECK(Near((*frame)[column], moved[column], 1e-5f));
		CHECK_FALSE(GetVolumeFrame(glm::scale(moved, { 1.0f, 0.0f, 1.0f })));
	}

	TEST_CASE("The component reads and writes its fields and refuses what makes no volume")
	{
		const auto* info = ComponentRegistry::Find("IrradianceVolume");
		REQUIRE(info);
		CHECK(bool(info->AssetFields == std::vector<std::string>{ "Probes" }));
		Scene scene;
		Entity entity = scene.CreateEntity("Volume");
		std::string error;
		const nlohmann::json data = { { "Enabled", false }, { "Priority", 3 }, { "Size", { 1.0, 2.0, 3.0 } }, { "Spacing", 0.5 }, { "Intensity", 2.0 }, { "BlendDistance", 0.25 }, { "Probes", "Assets/A.bprobes" } };
		REQUIRE_MESSAGE(info->Deserialize(entity, data, error), error);
		CHECK(info->Serialize(entity) == data);
		const nlohmann::json refused = { { "Size", { 1.0, 0.0, 1.0 } }, { "Spacing", 0.01 }, { "Intensity", -1.0 }, { "BlendDistance", -0.1 }, { "Priority", -1 } };
		for (const auto& [field, value] : refused.items())
		{
			CHECK_FALSE(info->Deserialize(entity, { { field, value } }, error));
			CHECK_MESSAGE(Contains(error, field), error);
		}
		CHECK(info->Serialize(entity) == data);
	}

	TEST_CASE("What moves is left out of a bake, and what carries a volume is not")
	{
		const auto scene = CreateRef<Scene>();
		const auto add = [&](const char* name, Entity parent = {}) {
			Entity entity = scene->CreateEntity(name);
			if (parent)
				scene->SetParent(entity, parent, false);
			return entity;
		};
		add("Floor").AddComponent<RigidBodyComponent>();
		Entity crate = add("Crate");
		crate.AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
		add("Lamp on the crate", crate).AddComponent<PointLightComponent>();
		add("Hero").AddComponent<CharacterControllerComponent>();
		add("Dancer").AddComponent<AnimatorComponent>();
		add("Fan").AddComponent<PropertyAnimationComponent>().Tracks.emplace_back();
		// Follows a bone of an entity it is no child of.
		add("Lantern").AddComponent<BoneAttachmentComponent>().Target = scene->FindEntityByName("Dancer").GetUUID();
		// A timeline moves the door, not the entity that holds it.
		add("Door");
		add("Director").AddComponent<PropertyAnimationComponent>().Tracks.emplace_back().Target = scene->FindEntityByName("Door").GetUUID();
		add("Mist").AddComponent<FogComponent>();
		Entity ship = add("Ship");
		ship.AddComponent<RigidBodyComponent>().Type = RigidBodyType::Kinematic;
		add("Hull", ship);
		add("Cabin", ship).AddComponent<IrradianceVolumeComponent>();
		add("Ball", ship).AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
		CHECK(PrepareBakeScene(*scene) == 8);
		std::string left;
		for (Entity entity : scene->GetAllEntitiesOrdered())
		{
			left += entity.GetName() + ",";
			CHECK_FALSE(entity.HasComponent<FogComponent>());
		}
		CHECK(left == "Floor,Director,Mist,Ship,Hull,Cabin,");
	}

	TEST_CASE("lighting.bake writes a file per volume beside the scene and points the volumes at them")
	{
		TempProject project("LightingCommands");
		AutomationSession session;
		CommandRegistry commands;
		const auto run = [&](const std::string& command, const nlohmann::json& params = nlohmann::json::object()) { return commands.HandleRequest(session, { { "command", command }, { "params", params } }); };
		const auto fails = [&](const std::string& reason) {
			const nlohmann::json reply = run("lighting.bake");
			CHECK_FALSE(reply["ok"].get<bool>());
			CHECK_MESSAGE(Contains(reply["error"].get<std::string>(), reason), reply.dump());
		};
		Entity volume = session.GetScene()->CreateEntityWithUUID(77, "Volume");
		volume.AddComponent<IrradianceVolumeComponent>();
		fails("needs a host that renders");
		uint32_t bounces = 0;
		std::string failure;
		session.BakeLighting = [&](const Ref<Scene>& scene, const ProbeBakeSettings& settings, std::string& outError) -> std::optional<BakedLighting> {
			bounces = settings.Bounces;
			outError = failure;
			if (!failure.empty())
				return std::nullopt;
			CHECK(scene == session.GetEditScene());
			BakedLighting baked;
			baked.Volumes.push_back({ 77, CreateRef<const IrradianceProbes>(MakeProbes({ 5, 2, 5 }, { 10.0f, 4.0f, 10.0f })) });
			return baked;
		};
		fails("save the scene first");
		REQUIRE(run("scene.save", { { "path", "Assets/Scenes/Hall.bscene" } })["ok"].get<bool>());
		CHECK(Contains(run("lighting.info")["result"]["volumes"][0]["problem"].get<std::string>(), "not baked"));
		REQUIRE(run("play.start")["ok"].get<bool>());
		fails("stop Play");
		REQUIRE(run("play.stop")["ok"].get<bool>());
		failure = "no light today";
		fails("no light today");
		CHECK_FALSE(session.IsDirty());
		CHECK_FALSE(run("lighting.bake", { { "bounces", 9 } })["ok"].get<bool>());

		failure.clear();
		nlohmann::json reply = run("lighting.bake");
		REQUIRE_MESSAGE(reply["ok"].get<bool>(), reply.dump());
		CHECK(bounces == 3);
		const std::string path = "Assets/Scenes/Hall_Lighting/77.bprobes";
		CHECK(reply["result"]["volumes"][0]["path"] == path);
		CHECK(reply["result"]["volumes"][0]["probes"] == 50);
		// Playing copied the scene, and the edit scene is the one that changes.
		Entity edited = session.GetEditScene()->GetEntityByUUID(77);
		CHECK(edited.GetComponent<IrradianceVolumeComponent>().Probes == path);
		CHECK(session.IsDirty());
		CHECK(FileSystem::Exists(Project::ResolvePath(path)));
		CHECK(run("lighting.info")["result"]["volumes"][0]["problem"].is_null());
		REQUIRE(run("scene.save")["ok"].get<bool>());
		// Again: the new file is read, and the scene has nothing to save.
		const auto before = AssetManager::GetIrradianceProbes(path);
		REQUIRE(before);
		REQUIRE(run("lighting.bake", { { "bounces", 1 } })["ok"].get<bool>());
		CHECK(bounces == 1);
		CHECK(AssetManager::GetIrradianceProbes(path) != before);
		CHECK_FALSE(session.IsDirty());

		// Validation sees damaged files and light that no longer fits.
		CHECK_FALSE(Contains(run("project.validate").dump(), "IrradianceVolume"));
		edited.GetComponent<IrradianceVolumeComponent>().Spacing = 1.0f;
		REQUIRE(run("scene.save")["ok"].get<bool>());
		CHECK(Contains(run("project.validate").dump(), "lighting.bake again"));
		project.WriteFile(path, "nonsense");
		CHECK(Contains(run("project.validate").dump(), "invalid light probes: not a light probe file"));
		AssetManager::Reload(path);
		CHECK_FALSE(AssetManager::GetIrradianceProbes(path));
		CHECK(Contains(run("lighting.info")["result"]["volumes"][0]["problem"].get<std::string>(), "cannot be loaded: not a light probe file"));
	}
}
