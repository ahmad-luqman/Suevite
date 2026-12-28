#include "TestUtils.h"

#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/DecalMarks.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>
#include <Suevite/Scripting/ScriptEngine.h>

#include <glm/glm.hpp>

#include <string>
#include <vector>

using namespace Suevite;

namespace {

	std::string Run(Scene& scene, const std::string& code)
	{
		std::string result;
		CHECK_MESSAGE(scene.GetScriptEngine()->ExecuteString(code, result), result);
		return result;
	}

	size_t CountDecals(Scene& scene)
	{
		return scene.FindEntitiesByName("Decal").size();
	}

	bool Near(const glm::vec3& a, const glm::vec3& b)
	{
		return glm::distance(a, b) < 1e-4f;
	}

}

TEST_SUITE("DecalMarks")
{
	TEST_CASE("Marks face along the surface's normal, upright, and turn counterclockwise")
	{
		const auto axes = [](const glm::vec3& normal, float degrees) { return glm::mat3_cast(DecalMarks::GetRotation(normal, glm::radians(degrees))); };
		for (const glm::vec3 normal : { glm::vec3(0, 0, 1), { 0, 0, -1 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 3, -2, 0.5 }, { 0.01f, 5, 0 } })
			for (const float angle : { 0.0f, 90.0f, -400.0f })
			{
				CAPTURE(normal.x);
				CAPTURE(normal.y);
				CHECK(Near(axes(normal, angle)[2], glm::normalize(normal)));
			}
		CHECK(Near(axes({ 1, 0, 0 }, 0)[1], { 0, 1, 0 }));
		CHECK(Near(axes({ 0, 1, 0 }, 0)[1], { 0, 0, -1 }));
		CHECK(Near(axes({ 0, 0, 1 }, 0)[0], { 1, 0, 0 }));
		CHECK(Near(axes({ 0, 0, 1 }, 90)[0], { 0, 1, 0 }));
	}

	TEST_CASE("A group keeps to its limit by dropping the oldest, and what is gone does not count")
	{
		Scene scene;
		DecalMarks marks;
		const auto add = [&](const std::string& group, uint32_t limit) {
			Entity entity = scene.CreateEntity("Decal");
			entity.AddComponent<DecalComponent>();
			const UUID id = entity.GetUUID();
			marks.Add(scene, entity, { .Group = group, .Limit = limit });
			return id;
		};
		const UUID other = add("Other", 1), first = add("", 3), second = add("", 3), third = add("", 3);
		CHECK(marks.GetCount("") == 3);
		scene.DestroyEntity(scene.GetEntityByUUID(second));
		const UUID fourth = add("", 3);
		CHECK(scene.GetEntityByUUID(first));
		const UUID fifth = add("", 3);
		CHECK_FALSE(scene.GetEntityByUUID(first));
		CHECK(scene.GetEntityByUUID(third));
		// A smaller limit applies at once.
		const UUID last = add("", 1);
		for (const UUID gone : { third, fourth, fifth })
			CHECK_FALSE(scene.GetEntityByUUID(gone));
		CHECK(scene.GetEntityByUUID(last));
		CHECK(scene.GetEntityByUUID(other));
		CHECK(marks.GetCount("Other") == 1);

		// One that a script made something else is neither counted nor destroyed.
		scene.GetEntityByUUID(last).RemoveComponent<DecalComponent>();
		const UUID next = add("", 1);
		CHECK(marks.GetCount("") == 1);
		CHECK(scene.GetEntityByUUID(last));
		CHECK(scene.GetEntityByUUID(next));
	}

	TEST_CASE("Marks keep their turn and size on what is scaled unevenly or mirrored, and move with it")
	{
		for (const glm::vec3 scale : { glm::vec3(2, 1, 1), { 0.5f, 3, 1 }, { -2, 1, 4 }, { 2, 2, 2 } })
		{
			CAPTURE(scale.x);
			Scene scene;
			Entity parent = scene.CreateEntity("Parent"), crate = scene.CreateEntity("Crate"), decal = scene.CreateEntity("Decal");
			parent.GetTransform().Translation = { 1, 2, 3 };
			scene.SetParent(crate, parent, false);
			crate.GetTransform().Rotation = DecalMarks::GetRotation({ 1, 2, 0.5f }, 0.3f);
			crate.GetTransform().Scale = scale;
			decal.AddComponent<DecalComponent>();
			decal.GetTransform().Translation = { 2, 2.5f, 3 };
			decal.GetTransform().Rotation = DecalMarks::GetRotation({ 0, 0.2f, 1 }, glm::radians(45.0f));
			const glm::mat4 placed = scene.GetWorldTransform(decal);
			const auto same = [](const glm::mat4& a, const glm::mat4& b) { return Near(a[0], b[0]) && Near(a[1], b[1]) && Near(a[2], b[2]) && Near(a[3], b[3]); };

			const Entity mount = DecalMarks::Attach(scene, decal, crate);
			const bool mounted = bool(mount);
			CHECK(mounted == (scale.x != scale.y));
			CHECK(same(scene.GetWorldTransform(decal), placed));
			// Turning what it is on turns it as a rigid body.
			const glm::mat4 turn = glm::mat4_cast(DecalMarks::GetRotation({ -1, 0.5f, 0 }, 1.0f));
			parent.GetTransform().Rotation = glm::quat_cast(turn);
			glm::mat4 around = turn;
			around[3] = glm::vec4(glm::vec3(1, 2, 3) - glm::vec3(turn * glm::vec4(1, 2, 3, 0)), 1.0f);
			CHECK(same(scene.GetWorldTransform(decal), around * placed));

			// The mount goes with the mark, whoever destroys that.
			DecalMarks marks;
			marks.Add(scene, decal, { .Lifetime = 1.0f }, mount);
			const size_t count = scene.GetEntityCount();
			if (scale.x > 1.0f)
				scene.DestroyEntity(decal);
			marks.Update(scene, 1.0f);
			CHECK(scene.GetEntityCount() == 2);
			CHECK(count == (mounted ? 4 : 3));
		}
		// Nothing can be placed on what has no size.
		Scene scene;
		Entity flat = scene.CreateEntity("Flat"), decal = scene.CreateEntity("Decal");
		flat.GetTransform().Scale = { 1, 0, 1 };
		CHECK_FALSE(DecalMarks::Attach(scene, decal, flat));
		CHECK_FALSE(decal.GetParent());
	}

	TEST_CASE("Marks fade from the opacity they have and then are gone")
	{
		Scene scene;
		DecalMarks marks;
		Entity fading = scene.CreateEntity("Decal"), staying = scene.CreateEntity("Decal"), sudden = scene.CreateEntity("Decal");
		fading.AddComponent<DecalComponent>().Opacity = 0.8f;
		staying.AddComponent<DecalComponent>();
		sudden.AddComponent<DecalComponent>();
		const UUID fadingId = fading.GetUUID(), suddenId = sudden.GetUUID();
		marks.Add(scene, fading, { .Lifetime = 4.0f, .FadeTime = 2.0f });
		marks.Add(scene, staying, {});
		marks.Add(scene, sudden, { .Lifetime = 4.0f, .FadeTime = 0.0f });
		marks.Update(scene, 2.0f);
		CHECK(fading.GetComponent<DecalComponent>().Opacity == 0.8f);
		marks.Update(scene, 0.5f);
		CHECK(fading.GetComponent<DecalComponent>().Opacity == doctest::Approx(0.6f));
		marks.Update(scene, 1.0f);
		CHECK(fading.GetComponent<DecalComponent>().Opacity == doctest::Approx(0.2f));
		CHECK(sudden.GetComponent<DecalComponent>().Opacity == 1.0f);
		marks.Update(scene, 0.5f);
		CHECK_FALSE(scene.GetEntityByUUID(fadingId));
		CHECK_FALSE(scene.GetEntityByUUID(suddenId));
		marks.Update(scene, 1000.0f);
		CHECK(staying.GetComponent<DecalComponent>().Opacity == 1.0f);
		// A decal that a script made something else is let go.
		staying.RemoveComponent<DecalComponent>();
		marks.Update(scene, 1.0f);
		CHECK(marks.GetCount("") == 0);
	}

	TEST_CASE("Scene.AddDecal places a mark where a ray hit, on what moves as its child")
	{
		SueviteTest::TempProject project("AddDecal");
		Scene scene;
		Entity wall = scene.CreateEntity("Wall");
		wall.AddComponent<RigidBodyComponent>();
		wall.AddComponent<BoxColliderComponent>();
		Entity crate = scene.CreateEntity("Crate");
		crate.GetTransform().Translation = { 5.0f, 0.0f, 0.0f };
		crate.GetTransform().Scale = glm::vec3(2.0f);
		auto& body = crate.AddComponent<RigidBodyComponent>();
		body.Type = RigidBodyType::Kinematic;
		crate.AddComponent<BoxColliderComponent>();
		scene.OnRuntimeStart();
		scene.OnUpdate(SueviteTest::Step);
		Run(scene, R"(
			OnWall = Scene.AddDecal(Physics.Raycast(Vec3(0.2, 0.1, 5), Vec3(0, 0, -1), 10), { Angle = 90, Decal = { Size = { 0.5, 0.25, 0.1 }, Opacity = 0.5 } })
			OnCrate = Scene.AddDecal(Physics.Raycast(Vec3(5, 0, 5), Vec3(0, 0, -1), 10))
			Left = Scene.AddDecal(Physics.Raycast(Vec3(5, 0, 5), Vec3(0, 0, -1), 10), { Attach = false })
			ByHand = Scene.AddDecal({ Point = Vec3(1, 2, 3), Normal = Vec3(0, 7, 0) }))");
		CHECK(Run(scene, "local p = OnWall.WorldPosition return string.format('%.3f %.3f %.3f', p.x, p.y, p.z)") == "0.200 0.100 0.500");
		CHECK(Run(scene, "local d = OnWall:GetComponent('Decal') return d.Size[2] .. ' ' .. d.Opacity") == "0.25 0.5");
		CHECK(Run(scene, "local up = OnWall.Rotation * Vec3(1, 0, 0) return string.format('%.2f', up.y)") == "1.00");
		CHECK(Run(scene, "return tostring(OnWall:GetParent()) .. OnCrate:GetParent().Name .. tostring(Left:GetParent())") == "nilCratenil");
		CHECK(Run(scene, "local up = ByHand.Rotation * Vec3(0, 0, 1) return string.format('%.2f', up.y)") == "1.00");
		// It keeps its size on a scaled crate, and goes where the crate goes.
		Run(scene, "Scene.FindEntityByName('Crate').WorldPosition = Vec3(5, 3, 0)");
		CHECK(Run(scene, "local p = OnCrate.WorldPosition return string.format('%.2f %.2f %.2f', p.x, p.y, p.z)") == "5.00 3.00 1.00");
		CHECK(glm::length(glm::vec3(scene.GetWorldTransform(crate.GetChildren().at(0))[0])) == doctest::Approx(1.0f));

		Run(scene, "for i = 1, 10 do Scene.AddDecal({ Point = Vec3(i, 0, 0), Normal = Vec3(0, 1, 0) }, { Group = 'Shots', Limit = 4, Lifetime = 1, FadeTime = 0.5 }) end");
		scene.OnUpdate(SueviteTest::Step);
		CHECK(CountDecals(scene) == 8);
		// Time that stands still fades nothing.
		Run(scene, "Time.SetScale(0)");
		for (int i = 0; i < 90; i++)
			scene.OnUpdate(SueviteTest::Step);
		CHECK(CountDecals(scene) == 8);
		Run(scene, "Time.SetScale(1)");
		for (int i = 0; i < 62; i++)
			scene.OnUpdate(SueviteTest::Step);
		CHECK(CountDecals(scene) == 4);
		scene.OnRuntimeStop();
	}

	TEST_CASE("Scene.AddDecal refuses what it cannot use, and leaves nothing behind")
	{
		Scene scene;
		scene.OnRuntimeStart();
		const std::vector<std::pair<std::string, std::string>> wrong = {
			{ "{}", "expected a hit" },
			{ "{ Point = Vec3(0, 0, 0), Normal = 3 }", "expected a hit" },
			{ "{ Point = Vec3(0, 0, 0), Normal = Vec3(0, 1, 0), Entity = 'Wall' }", "expected a hit" },
			{ "{ Point = Vec3(0, 0, 0), Normal = Vec3(0, 0, 0) }", "Normal must not be zero" },
			{ "{ Point = Vec3(0 / 0, 0, 0), Normal = Vec3(0, 1, 0) }", "Point must be finite" },
			{ "Hit, 5", "options must be a table" },
			{ "Hit, { Life = 5 }", "unknown option 'Life'" },
			{ "Hit, { 5 }", "unknown option" },
			{ "Hit, { Lifetime = -1 }", "Lifetime must be a number that is not negative" },
			{ "Hit, { FadeTime = 'long' }", "FadeTime" },
			{ "Hit, { Angle = 1 / 0 }", "Angle must be a number" },
			{ "Hit, { Limit = 0 }", "Limit must be a whole number" },
			{ "Hit, { Limit = 2.5 }", "Limit must be a whole number" },
			{ "Hit, { Group = 5 }", "Group must be a string" },
			{ "Hit, { Attach = 1 }", "Attach must be a boolean" },
			{ "Hit, { Decal = 'Hole.png' }", "Decal must be a table" },
			{ "Hit, { Decal = { Opacity = 3 } }", "Opacity" },
			{ "setmetatable({}, { __index = function() while true do end end })", "expected a hit" },
		};
		Run(scene, "Hit = { Point = Vec3(0, 0, 0), Normal = Vec3(0, 1, 0) }");
		for (const auto& [arguments, message] : wrong)
		{
			CAPTURE(arguments);
			const std::string result = Run(scene, "local ok, err = pcall(Scene.AddDecal, " + arguments + ") return tostring(ok) .. tostring(err)");
			CHECK(result.starts_with("false"));
			CHECK_MESSAGE(result.find(message) != std::string::npos, result);
		}
		scene.OnUpdate(SueviteTest::Step);
		CHECK(CountDecals(scene) == 0);
		scene.OnRuntimeStop();
	}
}
