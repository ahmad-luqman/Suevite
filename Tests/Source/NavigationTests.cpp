#include "NetworkTestUtils.h"
#include "TestUtils.h"

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/NavMeshData.h>
#include <Suevite/Automation/AutomationSession.h>
#include <Suevite/Automation/CommandRegistry.h>
#include <Suevite/Math/Math.h>
#include <Suevite/Math/Random.h>
#include <Suevite/Navigation/NavMeshBaker.h>
#include <Suevite/Navigation/NavMeshSet.h>
#include <Suevite/Navigation/NavigationSystem.h>
#include <Suevite/Physics/StaticPhysicsShapes.h>
#include <Suevite/Renderer/DebugDraw.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>
#include <Suevite/Scene/SceneSerializer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace Suevite;
using SueviteTest::TempProject;

namespace {

	constexpr float Step = 1.0f / 60.0f;

	bool Contains(const std::string& text, const std::string& part)
	{
		return text.find(part) != std::string::npos;
	}

	float LevelDistance(const glm::vec3& a, const glm::vec3& b)
	{
		return glm::length(glm::vec2(a.x - b.x, a.z - b.z));
	}

	// A 20 x 20 m floor whose top is at 0 with a NavMesh around it, and what tests put on it.
	struct Level
	{
		Scene World;
		Entity Mesh;
		// Agents move in the order of their IDs.
		uint64_t NextAgent = 1000;

		explicit Level(bool wall = false)
		{
			AddBox("Floor", { 0.0f, -0.5f, 0.0f }, { 20.0f, 1.0f, 20.0f });
			if (wall)
				AddBox("Wall", { -2.0f, 1.0f, 0.0f }, { 16.0f, 2.0f, 1.0f });
			Mesh = World.CreateEntity("Mesh");
			Mesh.AddComponent<NavMeshComponent>().Size = { 20.0f, 6.0f, 20.0f };
		}

		NavMeshComponent& Settings() { return Mesh.GetComponent<NavMeshComponent>(); }

		Entity AddBox(const std::string& name, const glm::vec3& center, const glm::vec3& size, const glm::vec3& euler = glm::vec3(0.0f))
		{
			Entity box = World.CreateEntity(name);
			box.GetTransform().Translation = center;
			box.GetTransform().SetRotationEuler(euler);
			box.AddComponent<RigidBodyComponent>();
			box.AddComponent<BoxColliderComponent>().HalfExtents = size * 0.5f;
			return box;
		}

		// Moves by its transform, or with a CharacterController whose capsule stands on its origin.
		Entity AddAgent(const std::string& name, const glm::vec3& position, bool character = false)
		{
			Entity agent = World.CreateEntityWithUUID(NextAgent++, name);
			agent.GetTransform().Translation = position;
			agent.AddComponent<NavAgentComponent>();
			if (character)
			{
				auto& capsule = agent.AddComponent<CapsuleColliderComponent>();
				capsule.HalfHeight = 0.5f;
				capsule.Offset = { 0.0f, 1.0f, 0.0f };
				agent.AddComponent<CharacterControllerComponent>();
			}
			return agent;
		}

		Ref<const NavMeshData> Bake()
		{
			std::string error;
			auto mesh = BakeNavMesh(World, Mesh, error);
			REQUIRE_MESSAGE(mesh, error);
			return mesh;
		}

		std::string BakeError()
		{
			std::string error;
			CHECK_FALSE(BakeNavMesh(World, Mesh, error));
			return error;
		}

		NavMeshSet Query()
		{
			NavMeshSet meshes;
			meshes.SetMesh(Mesh.GetUUID(), Bake());
			meshes.Refresh(World);
			REQUIRE(meshes.GetMeshes().size() == 1);
			return meshes;
		}

		NavigationSystem& Play()
		{
			World.OnSimulationStart();
			std::string error;
			REQUIRE_MESSAGE(World.GetNavigationSystem()->Bake(Mesh, error), error);
			return *World.GetNavigationSystem();
		}

		void Run(float seconds, float step = Step)
		{
			const long steps = std::lround(seconds / step);
			for (long i = 0; i < steps; i++)
				World.OnUpdate(step);
		}

		glm::vec3 PositionOf(Entity entity) { return glm::vec3(World.GetWorldTransform(entity)[3]); }
		NavAgentState StateOf(Entity entity) { return World.GetNavigationSystem()->GetStatus(entity).State; }
	};

}

TEST_SUITE("NavMeshBaker")
{
	TEST_CASE("Agents step over low bumps and stay out from under low ceilings")
	{
		Level level;
		// Its sides are too steep to stand on, but it is lower than a step.
		Entity bump = level.World.CreateEntity("Bump");
		bump.GetTransform().Translation = { -5.0f, -0.15f, 0.0f };
		bump.AddComponent<RigidBodyComponent>();
		bump.AddComponent<SphereColliderComponent>().Radius = 0.35f;
		level.AddBox("Low", { 0.0f, 1.7f, 0.0f }, { 4.0f, 0.2f, 4.0f });
		level.AddBox("High", { 6.0f, 2.3f, 0.0f }, { 4.0f, 0.2f, 4.0f });
		const NavMeshSet meshes = level.Query();
		CHECK(meshes.FindNearest({ -5.3f, 0.1f, 0.0f }, 0.3f));
		CHECK_FALSE(meshes.FindNearest({ 0.0f, 0.0f, 0.0f }, 1.0f));
		CHECK(meshes.FindNearest({ 6.0f, 0.0f, 0.0f }, 0.3f));
		// Without a radius nothing else keeps them out.
		level.Settings().AgentRadius = 0.0f;
		CHECK_FALSE(level.Query().FindNearest({ 0.0f, 0.0f, 0.0f }, 1.0f));
	}

	TEST_CASE("Outlines that would make a polygon without a width are drawn anew")
	{
		Level level;
		level.AddBox("Large floor", { 0.0f, -0.5f, 0.0f }, { 38.5f, 1.0f, 38.5f });
		Entity rock = level.World.CreateEntity("Rock");
		rock.GetTransform().Translation = { 16.52f, -0.85f, -10.18f };
		rock.GetTransform().SetRotationEuler(glm::radians(glm::vec3(20.94f, 4.86f, 0.0f)));
		rock.AddComponent<RigidBodyComponent>();
		rock.AddComponent<SphereColliderComponent>().Radius = 1.88f;
		level.Mesh.GetTransform().SetRotationEuler(glm::radians(glm::vec3(0.0f, 52.15f, 0.0f)));
		NavMeshComponent& settings = level.Settings();
		settings.Size = { 38.5f, 10.0f, 38.5f };
		settings.CellSize = 0.1f;
		settings.AgentRadius = 0.3f;
		settings.MaxSlope = 49.54f;
		CHECK(level.Bake()->ValidateTiles().empty());
	}

	TEST_CASE("A floor is walkable up to the agent's radius from its edges, at its height")
	{
		Level level;
		const auto mesh = level.Bake();
		// 0.5 m are four cells of 0.15 m.
		CHECK(mesh->GetArea() == doctest::Approx(18.8f * 18.8f).epsilon(0.03));
		CHECK(mesh->GetTileCounts() == glm::uvec2(2));
		for (const NavMeshData::Tile& tile : mesh->Tiles)
			for (size_t vertex = 0; vertex < tile.Vertices.size(); vertex++)
			{
				const glm::vec3 position = mesh->GetVertex(tile, static_cast<uint16_t>(vertex));
				CHECK(position.y >= -0.001f);
				CHECK(position.y < 0.16f);
				CHECK(std::max(std::abs(position.x), std::abs(position.z)) <= 9.7f);
			}
		// The same again to the bit, whatever the workers' order.
		CHECK(level.Bake()->Serialize() == mesh->Serialize());
	}

	TEST_CASE("Walls, and what is inside them, are left out")
	{
		Level level;
		const float open = level.Bake()->GetArea();
		// Large enough that the floor under it would be a room of its own.
		level.AddBox("Block", { 0.0f, 2.0f, 0.0f }, { 8.0f, 6.0f, 8.0f });
		NavMeshSet meshes = level.Query();
		const float area = meshes.GetMeshes()[0].Surface->GetData()->GetArea();
		CHECK(area == doctest::Approx(open - 9.2f * 9.2f).epsilon(0.05));
		CHECK_FALSE(meshes.FindNearest({ 0.0f, 0.0f, 0.0f }, 3.0f));
		const auto beside = meshes.FindNearest({ 3.0f, 0.0f, 0.0f });
		REQUIRE(beside);
		CHECK(beside->Position.x == doctest::Approx(4.6f).epsilon(0.05));
	}

	TEST_CASE("Turned and round colliders are left out too, and the tops of low ones are walkable")
	{
		Level level;
		level.AddBox("Turned", { -4.0f, 1.0f, 0.0f }, { 4.0f, 4.0f, 4.0f }, { 0.0f, glm::radians(45.0f), 0.0f });
		Entity ball = level.World.CreateEntity("Ball");
		ball.GetTransform().Translation = { 4.0f, 0.0f, 0.0f };
		ball.AddComponent<RigidBodyComponent>();
		ball.AddComponent<SphereColliderComponent>().Radius = 2.5f;
		level.AddBox("Step", { 0.0f, 0.1f, 7.0f }, { 4.0f, 0.2f, 3.0f });
		NavMeshSet meshes = level.Query();
		CHECK_FALSE(meshes.FindNearest({ -4.0f, 0.0f, 0.0f }, 1.5f));
		CHECK(meshes.FindNearest({ -6.0f, 0.0f, 2.0f }, 0.5f));
		CHECK_FALSE(meshes.FindNearest({ 4.0f, 0.0f, 0.0f }, 1.5f));
		const auto step = meshes.FindNearest({ 0.0f, 0.2f, 7.0f });
		REQUIRE(step);
		CHECK(step->Position.y == doctest::Approx(0.25f).epsilon(0.3));
		CHECK(LevelDistance(step->Position, { 0.0f, 0.0f, 7.0f }) < 0.01f);
	}

	TEST_CASE("Slopes and steps count up to their limits, and ceilings need room")
	{
		Level level;
		level.AddBox("Ramp", { 0.0f, 0.0f, 0.0f }, { 6.0f, 1.0f, 12.0f }, { glm::radians(30.0f), 0.0f, 0.0f });
		const glm::vec3 onRamp(0.0f, 1.8f, -2.0f);
		CHECK(level.Query().FindNearest(onRamp, 0.4f));
		level.Settings().MaxSlope = 25.0f;
		CHECK_FALSE(level.Query().FindNearest(onRamp, 0.4f));

		Level stairs;
		stairs.AddBox("Step", { 0.0f, 0.2f, -5.0f }, { 20.0f, 0.4f, 10.0f });
		stairs.Settings().StepHeight = 0.5f;
		auto path = stairs.Query().FindPath({ 0.0f, 0.0f, 5.0f }, { 0.0f, 0.4f, -5.0f });
		REQUIRE(path);
		CHECK(path->Complete);
		stairs.Settings().StepHeight = 0.2f;
		path = stairs.Query().FindPath({ 0.0f, 0.0f, 5.0f }, { 0.0f, 0.4f, -5.0f });
		REQUIRE(path);
		CHECK_FALSE(path->Complete);

		Level low;
		low.AddBox("Ceiling", { 0.0f, 1.9f, 0.0f }, { 6.0f, 0.2f, 6.0f });
		CHECK_FALSE(low.Query().FindNearest({ 0.0f, 0.0f, 0.0f }, 1.0f));
		low.Settings().AgentHeight = 1.5f;
		CHECK(low.Query().FindNearest({ 0.0f, 0.0f, 0.0f }, 1.0f));
	}

	TEST_CASE("Only static colliders on layers that the mesh's layer meets count")
	{
		Level level;
		const float open = level.Bake()->GetArea();
		Entity crate = level.AddBox("Crate", { 0.0f, 1.0f, 0.0f }, { 4.0f, 2.0f, 4.0f });
		auto& body = crate.GetComponent<RigidBodyComponent>();
		CHECK(level.Bake()->GetArea() < open - 10.0f);
		body.Type = RigidBodyType::Dynamic;
		CHECK(level.Bake()->GetArea() == doctest::Approx(open));
		body.Type = RigidBodyType::Static;
		body.IsTrigger = true;
		CHECK(level.Bake()->GetArea() == doctest::Approx(open));
		body.IsTrigger = false;

		TempProject project("NavigationLayers");
		std::string error;
		PhysicsLayers layers;
		REQUIRE(layers.Add("Ghost", error));
		REQUIRE(layers.Add("Glass", error));
		layers.SetCollides(1, 2, false);
		Project::GetActive()->GetConfig().Physics = layers;
		body.Layer = "Glass";
		CHECK(level.Bake()->GetArea() < open - 10.0f);
		level.Settings().Layer = "Ghost";
		CHECK(level.Bake()->GetArea() == doctest::Approx(open));
	}

	TEST_CASE("Triangle meshes are ground, and the box is where the mesh ends")
	{
		TempProject project("NavigationTriangles");
		Scene scene;
		Entity plane = scene.CreateEntity("Plane");
		plane.GetTransform().Scale = { 30.0f, 1.0f, 30.0f };
		plane.AddComponent<RigidBodyComponent>();
		plane.AddComponent<MeshColliderComponent>().Mesh = "builtin://Plane";
		Entity entity = scene.CreateEntity("Mesh");
		auto& component = entity.AddComponent<NavMeshComponent>();
		component.Size = { 5.0f, 2.0f, 5.0f };
		// Stretches the box alone.
		entity.GetTransform().Scale = { 2.0f, 1.0f, 1.0f };
		std::string error;
		const auto mesh = BakeNavMesh(scene, entity, error);
		REQUIRE_MESSAGE(mesh, error);
		CHECK(mesh->Size == glm::vec3(10.0f, 2.0f, 5.0f));
		// The ground goes on past the box, so no edge is kept clear of.
		CHECK(mesh->GetArea() == doctest::Approx(50.0f).epsilon(0.05));
	}

	TEST_CASE("Editing a collision mesh makes the bake out of date")
	{
		TempProject project("NavigationMeshEdit");
		// A square of ground whose last corner is at this height.
		const auto write = [&](const std::string& path, float height, std::array<uint16_t, 6> indices) {
			const float positions[12] = { -5, 0, -5, -5, 0, 5, 5, 0, 5, 5, height, -5 };
			std::string buffer(reinterpret_cast<const char*>(positions), sizeof(positions));
			buffer.append(reinterpret_cast<const char*>(indices.data()), sizeof(indices));
			const nlohmann::json gltf = {
				{ "asset", { { "version", "2.0" } } },
				{ "buffers", { { { "byteLength", buffer.size() }, { "uri", "data:application/octet-stream;base64," + SueviteTest::Base64(buffer.data(), buffer.size()) } } } },
				{ "bufferViews", { { { "buffer", 0 }, { "byteOffset", 0 }, { "byteLength", 48 } }, { { "buffer", 0 }, { "byteOffset", 48 }, { "byteLength", 12 } } } },
				{ "accessors", { { { "bufferView", 0 }, { "componentType", 5126 }, { "count", 4 }, { "type", "VEC3" }, { "min", { -5, 0, -5 } }, { "max", { 5, height, 5 } } }, { { "bufferView", 1 }, { "componentType", 5123 }, { "count", 6 }, { "type", "SCALAR" } } } },
				{ "meshes", { { { "primitives", { { { "attributes", { { "POSITION", 0 } } }, { "indices", 1 } } } } } } },
				{ "nodes", { { { "mesh", 0 } } } },
				{ "scenes", { { { "nodes", { 0 } } } } },
				{ "scene", 0 },
			};
			project.WriteFile(path, gltf.dump());
			AssetManager::Reload(path);
		};
		const std::string path = "Assets/Models/Ground.gltf";
		write(path, 0.0f, { 0, 1, 2, 0, 2, 3 });
		Scene scene;
		Entity ground = scene.CreateEntity("Ground");
		ground.AddComponent<RigidBodyComponent>();
		auto& collider = ground.AddComponent<MeshColliderComponent>();
		collider.Mesh = path;
		Entity entity = scene.CreateEntity("Mesh");
		entity.AddComponent<NavMeshComponent>().Size = { 20.0f, 6.0f, 20.0f };
		std::string error;
		const auto mesh = BakeNavMesh(scene, entity, error);
		REQUIRE_MESSAGE(mesh, error);
		const auto problem = [&]() {
			StaticPhysicsShapes shapes(scene);
			shapes.Refresh();
			return DescribeNavMeshProblem(entity, mesh.get(), &shapes);
		};
		CHECK(problem() == "");
		write(path, 2.0f, { 0, 1, 2, 0, 2, 3 });
		CHECK(Contains(problem(), "out of date"));
		// Neither the name nor the order of triangles and corners is a change.
		collider.Mesh = "Assets/Models/Moved.gltf";
		write(collider.Mesh, 0.0f, { 2, 3, 0, 1, 2, 0 });
		CHECK(problem() == "");
	}

	TEST_CASE("What cannot be baked says why")
	{
		Level level;
		level.Settings().Size = { 1000.0f, 6.0f, 1000.0f };
		CHECK(Contains(level.BakeError(), "too much for cells"));
		level.Settings().Size = { 20.0f, 1000.0f, 20.0f };
		CHECK(Contains(level.BakeError(), "a height of"));
		level.Settings() = {};
		level.Settings().CellSize = 0.01f;
		level.Settings().Size = glm::vec3(2.0f);
		level.Settings().AgentRadius = 2.0f;
		CHECK(Contains(level.BakeError(), "too small for agents with a radius"));
		level.Settings() = {};
		level.Settings().CellSize = 0.015f;
		level.Settings().Size = glm::vec3(2.0f);
		CHECK(Contains(level.BakeError(), "tall"));
		level.Settings() = {};
		level.Settings().AgentRadius = 12.0f;
		level.Settings().CellSize = 0.5f;
		CHECK(Contains(level.BakeError(), "stand nowhere"));
		level.Settings() = {};
		level.Mesh.GetTransform().Translation.y = 100.0f;
		CHECK(Contains(level.BakeError(), "no static colliders"));
		level.Mesh.GetTransform().Scale.x = 0.0f;
		CHECK(Contains(level.BakeError(), "transform"));
		level.Settings().Enabled = false;
		std::string error;
		CHECK_FALSE(BakeNavMeshes(level.World, error));
		CHECK(Contains(error, "no enabled NavMesh"));
	}

	TEST_CASE("A mesh is out of date once its colliders, box or agents change")
	{
		Level level(true);
		const auto mesh = level.Bake();
		const auto problem = [&](const NavMeshData* baked) { return DescribeNavMeshProblem(level.Mesh, baked, &static_cast<const StaticPhysicsShapes&>(StaticPhysicsShapes(level.World))); };
		CHECK(problem(mesh.get()).empty());
		CHECK(Contains(problem(nullptr), "not baked"));
		Entity wall = level.World.FindEntityByName("Wall");
		wall.GetTransform().Translation.x += 0.1f;
		CHECK(Contains(problem(mesh.get()), "colliders in its box changed"));
		CHECK(DescribeNavMeshProblem(level.Mesh, mesh.get(), nullptr).empty());
		wall.GetTransform().Translation.x -= 0.1f;
		wall.GetComponent<BoxColliderComponent>().HalfExtents.y += 0.1f;
		CHECK_FALSE(problem(mesh.get()).empty());
		wall.GetComponent<BoxColliderComponent>().HalfExtents.y -= 0.1f;
		CHECK(problem(mesh.get()).empty());
		// Outside the box, and moving all of it together, change nothing.
		level.AddBox("Far", { 40.0f, 0.0f, 0.0f }, glm::vec3(2.0f));
		CHECK(problem(mesh.get()).empty());
		for (Entity entity : level.World.GetRootEntities())
			entity.GetTransform().Translation += glm::vec3(32.0f, 4.0f, -16.0f);
		CHECK(problem(mesh.get()).empty());
		level.Settings().AgentRadius = 0.4f;
		CHECK(Contains(problem(mesh.get()), "other agents"));
		level.Settings().AgentRadius = 0.5f;
		level.Settings().Size.x = 21.0f;
		CHECK(Contains(problem(mesh.get()), "another size"));
	}

	TEST_CASE("Ranges are checked")
	{
		NavMeshComponent mesh;
		CHECK(ValidateNavMesh(mesh).empty());
		mesh.Size.z = 0.0f;
		CHECK(Contains(ValidateNavMesh(mesh), "Size"));
		mesh = {};
		mesh.CellSize = std::numeric_limits<float>::quiet_NaN();
		CHECK(Contains(ValidateNavMesh(mesh), "CellSize"));
		mesh = {};
		mesh.MaxSlope = 89.0f;
		CHECK(Contains(ValidateNavMesh(mesh), "MaxSlope"));
		NavAgentComponent agent;
		CHECK(ValidateNavAgent(agent).empty());
		agent.Radius = 0.0f;
		CHECK(Contains(ValidateNavAgent(agent), "Radius"));
		agent = {};
		agent.Speed = -1.0f;
		CHECK(Contains(ValidateNavAgent(agent), "Speed"));
	}
}

TEST_SUITE("NavMeshData")
{
	TEST_CASE("A mesh survives its file, and damaged files are refused")
	{
		Level level(true);
		level.AddBox("Ramp", { 6.0f, 0.0f, 5.0f }, { 3.0f, 1.0f, 6.0f }, { glm::radians(20.0f), 0.0f, 0.0f });
		const auto mesh = level.Bake();
		const std::vector<uint8_t> data = mesh->Serialize();
		std::string error;
		const auto parsed = NavMeshData::Parse(data, error);
		REQUIRE_MESSAGE(parsed, error);
		CHECK(parsed->Serialize() == data);
		CHECK(parsed->Agent == mesh->Agent);
		CHECK(parsed->SourceHash == mesh->SourceHash);
		CHECK(NavMeshSurface::Create(CreateRef<const NavMeshData>(*parsed)));

		const auto refuse = [&](const std::vector<uint8_t>& bytes, const std::string& reason) {
			error.clear();
			CHECK_FALSE(NavMeshData::Parse(bytes, error));
			CHECK_MESSAGE(Contains(error, reason), error);
		};
		refuse({}, "not a navigation mesh");
		for (const size_t size : { size_t{ 11 }, size_t{ 50 }, size_t{ 70 }, data.size() - 1 })
			refuse({ data.begin(), data.begin() + static_cast<std::ptrdiff_t>(size) }, "ends early");
		std::vector<uint8_t> changed = data;
		changed.push_back(0);
		refuse(changed, "too many");
		changed = data;
		changed[8] = 2;
		refuse(changed, "version 2");

		const auto broken = [&](const auto& change, const std::string& reason) {
			NavMeshData copy = *mesh;
			change(copy);
			CHECK_MESSAGE(Contains(copy.ValidateTiles(), reason), copy.ValidateTiles());
			refuse(copy.Serialize(), reason);
		};
		broken([](NavMeshData& m) { m.Tiles.clear(); }, "0 tiles");
		broken([](NavMeshData& m) { std::swap(m.Tiles[0], m.Tiles[1]); }, "not in order");
		broken([](NavMeshData& m) { m.Tiles[1] = m.Tiles[0]; }, "not in order");
		broken([](NavMeshData& m) { m.Tiles.back().X = 2; }, "outside the box");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons.clear(); }, "0 polygons");
		broken([](NavMeshData& m) { m.Tiles[0].Vertices[0].x = 129; }, "outside it");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons[0].Vertices[0] = 60000; }, "vertex that is not there");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons[0].Vertices[2] = NavMeshData::None; }, "fewer than three");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons[0].Neighbors[0] = 5000; }, "neighbor that is not there");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons[0].Neighbors[0] = NavMeshData::TileEdge + 4; }, "neighbor that is not there");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons[0].DetailTriangles = 0; }, "triangles are missing");
		broken([](NavMeshData& m) { m.Tiles[0].DetailTriangles[0][1] = 200; }, "corner that is not there");
		const auto flag = [](NavMeshData& m, uint8_t flags) {
			for (std::array<uint8_t, 4>& triangle : m.Tiles[0].DetailTriangles)
				triangle[3] = flags;
		};
		// Rays would walk in circles.
		broken([](NavMeshData& m) { std::swap(m.Tiles[0].Polygons[0].Vertices[0], m.Tiles[0].Polygons[0].Vertices[1]); }, "not convex");
		broken([](NavMeshData& m) { m.Tiles[0].Vertices[m.Tiles[0].Polygons[0].Vertices[1]] = m.Tiles[0].Vertices[m.Tiles[0].Polygons[0].Vertices[0]]; }, "without a length");
		broken([](NavMeshData& m) {
			NavMeshData::Polygon& polygon = m.Tiles[0].Polygons[0];
			for (uint32_t i = 0; i < polygon.GetVertexCount(); i++)
				m.Tiles[0].Vertices[polygon.Vertices[i]] = { i, 0, 0 };
		},
			   "a polygon ");
		const auto relink = [](NavMeshData& m, bool inside, uint16_t neighbor) {
			for (NavMeshData::Polygon& polygon : m.Tiles[0].Polygons)
				for (uint16_t& old : polygon.Neighbors)
					if (old != NavMeshData::None && (old < NavMeshData::TileEdge) == inside)
					{
						old = neighbor;
						return;
					}
			FAIL("no such edge");
		};
		broken([&](NavMeshData& m) { relink(m, true, 0); relink(m, true, 0); m.Tiles[0].Polygons[0].Neighbors[0] = 0; }, "share an edge");
		broken([&](NavMeshData& m) { relink(m, false, NavMeshData::TileEdge); }, "tile's side");
		// Detour would follow a null pointer.
		broken([&](NavMeshData& m) { flag(m, 0); }, "wrong edges");
		broken([&](NavMeshData& m) { flag(m, 2); }, "wrong edges");
		broken([](NavMeshData& m) { m.Tiles[0].DetailTriangles.push_back({ 0, 1, 2, 0 }); }, "belong to no polygon");
		broken([](NavMeshData& m) { m.Tiles[0].Polygons.back().DetailVertices++; m.Tiles[0].DetailVertices.emplace_back(0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f); }, "detail vertex lies outside");
		NavMeshData copy = *mesh;
		copy.Agent.CellSize = 0.0f;
		refuse(copy.Serialize(), "out of range");
		copy = *mesh;
		copy.Size.x = std::numeric_limits<float>::infinity();
		refuse(copy.Serialize(), "a size of");
	}
}

TEST_SUITE("NavMeshSet")
{
	TEST_CASE("Ways lead around walls")
	{
		Level level(true);
		const NavMeshSet meshes = level.Query();
		// The wall leaves a gap from x = 6 to the floor's edge.
		const auto path = meshes.FindPath({ -5.0f, 0.0f, 4.0f }, { -5.0f, 0.0f, -4.0f });
		REQUIRE(path);
		CHECK(path->Complete);
		REQUIRE(path->Points.size() >= 4);
		CHECK(LevelDistance(path->Points.front(), { -5.0f, 0.0f, 4.0f }) < 0.01f);
		CHECK(LevelDistance(path->Points.back(), { -5.0f, 0.0f, -4.0f }) < 0.01f);
		CHECK(std::ranges::max(path->Points, {}, &glm::vec3::x).x == doctest::Approx(6.6f).epsilon(0.05));
		CHECK(path->Length > 23.0f);
		CHECK(path->Length < 26.0f);

		const auto wall = meshes.Raycast({ -5.0f, 0.0f, 4.0f }, { -5.0f, 0.0f, -4.0f });
		REQUIRE(wall);
		CHECK(wall->Hit);
		CHECK(wall->Position.z == doctest::Approx(1.1f).epsilon(0.1));
		CHECK(wall->Normal.z == doctest::Approx(1.0f).epsilon(0.01));
		const auto open = meshes.Raycast({ -5.0f, 0.0f, 4.0f }, { 5.0f, 0.0f, 4.0f });
		REQUIRE(open);
		CHECK_FALSE(open->Hit);
		CHECK(LevelDistance(open->Position, { 5.0f, 0.0f, 4.0f }) < 0.01f);
		CHECK_FALSE(meshes.FindPath({ 0.0f, 0.0f, 50.0f }, { 0.0f, 0.0f, 4.0f }));
		CHECK_FALSE(meshes.FindPath({ 0.0f, 0.0f, 4.0f }, { 0.0f, 30.0f, 4.0f }));
		CHECK_FALSE(meshes.FindNearest(glm::vec3(1.0e30f)));

		// Closing the gap leaves the nearest place there is.
		level.AddBox("Door", { 8.0f, 1.0f, 0.0f }, { 4.0f, 2.0f, 1.0f });
		const auto closed = level.Query().FindPath({ -5.0f, 0.0f, 4.0f }, { -5.0f, 0.0f, -4.0f });
		REQUIRE(closed);
		CHECK_FALSE(closed->Complete);
		CHECK(LevelDistance(closed->Points.back(), { -5.0f, 0.0f, 1.1f }) < 0.3f);
	}

	TEST_CASE("Random places are on the ground, everywhere, the same for a seed, and within the circle asked for")
	{
		Level level(true);
		const NavMeshSet meshes = level.Query();
		Random random(7), again(7);
		int left = 0, behind = 0;
		for (int i = 0; i < 400; i++)
		{
			const auto point = meshes.GetRandomPoint(random);
			REQUIRE(point);
			CHECK(*point == *meshes.GetRandomPoint(again));
			CHECK(LevelDistance(meshes.FindNearest(*point)->Position, *point) < 0.01f);
			left += point->x < 0.0f ? 1 : 0;
			behind += point->z < 0.0f ? 1 : 0;
		}
		CHECK(left == doctest::Approx(200).epsilon(0.2));
		CHECK(behind == doctest::Approx(200).epsilon(0.2));

		const glm::vec3 center(-5.0f, 0.0f, 3.0f);
		glm::vec3 sum(0.0f);
		for (int i = 0; i < 400; i++)
		{
			const auto point = meshes.GetRandomPoint(center, 2.0f, random);
			REQUIRE(point);
			CHECK(LevelDistance(*point, center) <= 2.001f);
			// Behind the wall is near too, but not reached within the circle.
			CHECK(point->z > 1.0f);
			sum += *point;
		}
		CHECK(LevelDistance(sum / 400.0f, center) < 0.3f);
		CHECK_FALSE(meshes.GetRandomPoint({ 50.0f, 0.0f, 0.0f }, 2.0f, random));
		CHECK_FALSE(NavMeshSet().GetRandomPoint(random));
	}

	TEST_CASE("Agents use the mesh made for their size, and a mesh turns with its entity")
	{
		Level level;
		Entity large = level.World.CreateEntity("Large");
		auto& settings = large.AddComponent<NavMeshComponent>();
		settings.Size = { 20.0f, 6.0f, 20.0f };
		settings.AgentRadius = 1.5f;
		std::string error;
		const auto baked = BakeNavMeshes(level.World, error);
		REQUIRE(baked);
		REQUIRE(baked->size() == 2);
		NavMeshSet meshes;
		for (const BakedNavMesh& mesh : *baked)
			meshes.SetMesh(mesh.Entity, mesh.Mesh);
		meshes.Refresh(level.World);
		const auto radiusAt = [&](float agent) { return meshes.FindNearest(glm::vec3(0.0f), 5.0f, agent)->On->Surface->GetData()->Agent.AgentRadius; };
		CHECK(radiusAt(0.0f) == 0.5f);
		CHECK(radiusAt(0.5f) == 0.5f);
		CHECK(radiusAt(0.6f) == 1.5f);
		CHECK(radiusAt(9.0f) == 1.5f);
		// Kept while nothing changed.
		const auto surface = meshes.GetMeshes()[0].Surface;
		meshes.Refresh(level.World);
		CHECK(meshes.GetMeshes()[0].Surface == surface);
		large.GetComponent<NavMeshComponent>().Enabled = false;
		level.Mesh.GetTransform().Translation = { 100.0f, 0.0f, 0.0f };
		level.Mesh.GetTransform().SetRotationEuler({ 0.0f, 0.0f, glm::radians(90.0f) });
		meshes.Refresh(level.World);
		REQUIRE(meshes.GetMeshes().size() == 1);
		// Its up is now the world's -X.
		const auto place = meshes.FindNearest({ 99.5f, 3.0f, 2.0f });
		REQUIRE(place);
		CHECK(place->Position.x == doctest::Approx(100.0f).epsilon(0.002));
		CHECK(place->Position.y == doctest::Approx(3.0f));
	}

	TEST_CASE("Drawing shows outlines and ways")
	{
		Level level;
		const auto mesh = level.Bake();
		DebugDraw::Clear();
		DrawNavMesh(*mesh, glm::mat4(1.0f));
		CHECK(DebugDraw::GetLineCount() >= 8);
		DebugDraw::Clear();
		NavMeshSet meshes = level.Query();
		DrawNavPath(meshes, {});
		CHECK(DebugDraw::GetLineCount() == 0);
		DrawNavPath(meshes, { glm::vec3(0.0f), glm::vec3(1.0f) });
		CHECK(DebugDraw::GetLineCount() > 1);
		DebugDraw::Clear();

		// Over a bump, both stay above the ground.
		level.AddBox("Up", { -2.0f, 0.0f, 0.0f }, { 5.0f, 1.0f, 6.0f }, { 0.0f, 0.0f, glm::radians(20.0f) });
		level.AddBox("Down", { 2.5f, 0.0f, 0.0f }, { 5.0f, 1.0f, 6.0f }, { 0.0f, 0.0f, glm::radians(-20.0f) });
		const auto bumpy = level.Bake();
		meshes = level.Query();
		const auto highest = [] {
			float height = -10.0f;
			for (const DebugLineVertex& vertex : DebugDraw::TakeLines())
				height = std::max(height, vertex.Position.y);
			DebugDraw::Clear();
			return height;
		};
		const auto top = meshes.FindNearest({ 0.25f, 1.5f, 0.0f });
		REQUIRE(top);
		REQUIRE(top->Position.y > 1.0f);
		const auto way = meshes.FindPath({ -6.0f, 0.0f, 0.0f }, { 6.0f, 0.0f, 0.0f });
		REQUIRE(way);
		DrawNavPath(meshes, way->Points);
		CHECK(highest() > top->Position.y - 0.1f);
		DrawNavMesh(*bumpy, glm::mat4(1.0f));
		CHECK(highest() > top->Position.y - 0.1f);
	}
}

TEST_SUITE("NavigationSystem")
{
	TEST_CASE("Agents walk around walls, turn where they go and arrive")
	{
		for (const bool character : { false, true })
		{
			CAPTURE(character);
			Level level(true);
			Entity agent = level.AddAgent("Agent", { -5.0f, 0.0f, 4.0f }, character);
			NavigationSystem& navigation = level.Play();
			const glm::vec3 goal(-5.0f, 0.0f, -4.0f);
			CHECK(level.StateOf(agent) == NavAgentState::Idle);
			navigation.SetDestination(agent, goal);
			CHECK(level.StateOf(agent) == NavAgentState::Moving);
			level.Run(2.0f);
			const auto status = navigation.GetStatus(agent);
			CHECK(status.State == NavAgentState::Moving);
			CHECK(glm::length(status.Velocity) == doctest::Approx(3.5f).epsilon(0.05));
			CHECK(status.RemainingDistance > 15.0f);
			CHECK(status.RemainingDistance < 20.0f);
			CHECK(status.Path.size() >= 3);
			const glm::vec3 forward = agent.GetTransform().Rotation * glm::vec3(0.0f, 0.0f, -1.0f);
			CHECK(glm::dot(forward, glm::normalize(glm::vec3(status.Velocity.x, 0.0f, status.Velocity.z))) > 0.98f);
			float highest = 0.0f;
			for (int i = 0; i < 480; i++)
			{
				level.World.OnUpdate(Step);
				const glm::vec3 position = level.PositionOf(agent);
				highest = std::max(highest, std::abs(position.y));
				// Never through the wall.
				if (position.x < 6.0f)
					CHECK(std::abs(position.z) > 0.95f);
			}
			CHECK(highest < 0.12f);
			CHECK(level.StateOf(agent) == NavAgentState::Arrived);
			CHECK(LevelDistance(level.PositionOf(agent), goal) < 0.15f);
			const glm::vec3 rest = level.PositionOf(agent);
			level.Run(0.5f);
			CHECK(LevelDistance(level.PositionOf(agent), rest) < 0.001f);
			CHECK(navigation.GetStatus(agent).Velocity == glm::vec3(0.0f));
			CHECK(navigation.GetStatus(agent).Path.empty());
		}
	}

	TEST_CASE("Two runs move agents to the same bit")
	{
		const auto run = [] {
			Level level(true);
			std::vector<Entity> agents;
			agents.reserve(12);
			for (int i = 0; i < 12; i++)
				agents.push_back(level.AddAgent("Agent", { -8.0f + static_cast<float>(i) * 1.2f, 0.0f, 4.0f }, i % 2 == 0));
			NavigationSystem& navigation = level.Play();
			for (Entity agent : agents)
				navigation.SetDestination(agent, { 0.0f, 0.0f, -5.0f });
			level.Run(6.0f);
			std::vector<glm::vec3> positions;
			positions.reserve(agents.size());
			for (Entity agent : agents)
				positions.push_back(level.PositionOf(agent));
			return positions;
		};
		CHECK(run() == run());
	}

	TEST_CASE("Agents keep clear of each other, and a group gathers around its goal")
	{
		Level level;
		std::vector<Entity> agents;
		for (int i = 0; i < 4; i++)
		{
			agents.push_back(level.AddAgent("East", { -6.0f, 0.0f, static_cast<float>(i) * 1.5f - 2.0f }));
			agents.push_back(level.AddAgent("West", { 6.0f, 0.0f, static_cast<float>(i) * 1.5f - 2.0f }));
		}
		NavigationSystem& navigation = level.Play();
		for (Entity agent : agents)
			navigation.SetDestination(agent, level.PositionOf(agent) * glm::vec3(-1.0f, 1.0f, 1.0f));
		const auto nearest = [&] {
			float distance = 100.0f;
			for (size_t a = 0; a < agents.size(); a++)
				for (size_t b = 0; b < a; b++)
					distance = std::min(distance, LevelDistance(level.PositionOf(agents[a]), level.PositionOf(agents[b])));
			return distance;
		};
		float closest = 100.0f;
		for (int i = 0; i < 600; i++)
		{
			level.World.OnUpdate(Step);
			closest = std::min(closest, nearest());
		}
		CHECK(closest > 0.8f);
		for (Entity agent : agents)
			CHECK(level.StateOf(agent) == NavAgentState::Arrived);

		for (Entity agent : agents)
			navigation.SetDestination(agent, { 0.0f, 0.0f, 0.0f });
		level.Run(10.0f);
		CHECK(nearest() > 0.8f);
		for (Entity agent : agents)
		{
			CHECK(level.StateOf(agent) == NavAgentState::Arrived);
			CHECK(LevelDistance(level.PositionOf(agent), glm::vec3(0.0f)) < 3.0f);
		}
	}

	TEST_CASE("An agent that stopped goes on from standing still")
	{
		Level level;
		Entity agent = level.AddAgent("Agent", { -6.0f, 0.0f, 0.0f });
		NavigationSystem& navigation = level.Play();
		for (int i = 0; i < 4; i++)
		{
			navigation.SetDestination(agent, { 6.0f, 0.0f, 0.0f });
			for (int frame = 0; frame < 40; frame++)
			{
				const float before = level.PositionOf(agent).x;
				level.World.OnUpdate(Step);
				CHECK(level.PositionOf(agent).x >= before);
				// From nothing, at the default 12 m/s^2.
				if (frame == 0)
					CHECK(level.PositionOf(agent).x - before < 0.01f);
			}
			navigation.Stop(agent);
			// Long enough, or too short, for a phantom to build up speed.
			level.Run(i % 2 ? 0.5f : 0.05f);
		}
	}

	TEST_CASE("In a network session, only the peer that decides an entity walks it")
	{
		NetworkTestUtils::Session session;
		constexpr uint64_t Mesh = 1, Agent = 2;
		const auto build = [](Scene& scene) {
			Entity floor = scene.CreateEntity("Floor");
			floor.GetTransform().Translation = { 0.0f, -0.5f, 0.0f };
			floor.AddComponent<RigidBodyComponent>();
			floor.AddComponent<BoxColliderComponent>().HalfExtents = { 10.0f, 0.5f, 10.0f };
			scene.CreateEntityWithUUID(Mesh, "Mesh").AddComponent<NavMeshComponent>().Size = { 20.0f, 6.0f, 20.0f };
			Entity agent = scene.CreateEntityWithUUID(Agent, "Agent");
			agent.AddComponent<NavAgentComponent>();
			agent.AddComponent<NetworkedComponent>();
		};
		Scene& host = session.StartHost(build);
		Scene& client = session.AddClient(build);
		REQUIRE(session.RunUntil([&] { return session.ClientNetwork(0).GetState() == NetConnectionState::Connected; }, 120));
		session.Run(30);
		std::string error;
		for (Scene* scene : { &host, &client })
			REQUIRE_MESSAGE(scene->GetNavigationSystem()->Bake(scene->GetEntityByUUID(Mesh), error), error);
		const auto place = [&](Scene& scene) { return scene.GetEntityByUUID(Agent).GetTransform().Translation; };

		// The client's wish moves nothing, there or on the host.
		client.GetNavigationSystem()->SetDestination(client.GetEntityByUUID(Agent), { 0.0f, 0.0f, 8.0f });
		session.Run(60);
		CHECK(LevelDistance(place(client), glm::vec3(0.0f)) < 0.01f);
		CHECK(LevelDistance(place(host), glm::vec3(0.0f)) < 0.01f);
		// The host's shows on both.
		host.GetNavigationSystem()->SetDestination(host.GetEntityByUUID(Agent), { 5.0f, 0.0f, 0.0f });
		session.Run(240);
		CHECK(LevelDistance(place(host), { 5.0f, 0.0f, 0.0f }) < 0.15f);
		CHECK(LevelDistance(place(client), { 5.0f, 0.0f, 0.0f }) < 0.15f);
	}

	TEST_CASE("A destination that creeps into reach of the mesh is found")
	{
		Level level;
		Entity agent = level.AddAgent("Agent", { 5.0f, 0.0f, 0.0f });
		NavigationSystem& navigation = level.Play();
		// The mesh ends near 9.4.
		const float reachable = 9.4f + NavMeshSet::DefaultReach;
		navigation.SetDestination(agent, { reachable + 0.4f, 0.0f, 0.0f });
		level.Run(0.2f);
		CHECK(level.StateOf(agent) == NavAgentState::Blocked);
		navigation.SetDestination(agent, { reachable - 0.4f, 0.0f, 0.0f });
		level.Run(3.0f);
		CHECK(level.StateOf(agent) == NavAgentState::Arrived);
	}

	TEST_CASE("Agents that would meet plan around each other")
	{
		// How far they swerve while still well apart.
		const auto swerve = [](NavAvoidance avoidance) {
			Level level;
			Entity east = level.AddAgent("East", { -5.0f, 0.0f, 0.0f });
			Entity west = level.AddAgent("West", { 5.0f, 0.0f, 0.1f });
			for (Entity agent : { east, west })
				agent.GetComponent<NavAgentComponent>().Avoidance = avoidance;
			NavigationSystem& navigation = level.Play();
			navigation.SetDestination(east, { 5.0f, 0.0f, 0.0f });
			navigation.SetDestination(west, { -5.0f, 0.0f, 0.1f });
			float sideways = 0.0f;
			while (LevelDistance(level.PositionOf(east), level.PositionOf(west)) > 1.5f)
			{
				level.World.OnUpdate(Step);
				sideways = std::max(sideways, std::abs(level.PositionOf(east).z));
				REQUIRE(level.PositionOf(east).x < 2.0f);
			}
			return sideways;
		};
		CHECK(swerve(NavAvoidance::Medium) > 0.2f);
		CHECK(swerve(NavAvoidance::Off) < 0.05f);
	}

	TEST_CASE("Agents turn the short way")
	{
		Level level;
		Entity agent = level.AddAgent("Agent", { 0.0f, 0.0f, 0.0f });
		// Facing nearly +Z, on one side of the half turn, and walking to the other side of it.
		agent.GetTransform().SetRotationEuler({ 0.0f, glm::radians(170.0f), 0.0f });
		NavigationSystem& navigation = level.Play();
		navigation.SetDestination(agent, { 1.2f, 0.0f, 6.0f });
		float sideways = 0.0f;
		for (int i = 0; i < 60; i++)
		{
			level.World.OnUpdate(Step);
			const glm::vec3 forward = agent.GetTransform().Rotation * glm::vec3(0.0f, 0.0f, -1.0f);
			sideways = std::max(sideways, std::abs(forward.x));
		}
		CHECK(sideways < 0.3f);
		CHECK((agent.GetTransform().Rotation * glm::vec3(0.0f, 0.0f, -1.0f)).x > 0.1f);
	}

	TEST_CASE("Doors do not slow agents down")
	{
		Level level;
		// 1.6 m wide, about the least that agents with a radius of 0.5 m get through with these cells.
		level.AddBox("West", { -5.4f, 1.0f, 0.0f }, { 9.2f, 2.0f, 1.0f });
		level.AddBox("East", { 5.4f, 1.0f, 0.0f }, { 9.2f, 2.0f, 1.0f });
		Entity agent = level.AddAgent("Agent", { -2.0f, 0.0f, 6.0f });
		agent.GetComponent<NavAgentComponent>().Speed = 8.0f;
		// Near, but not in its way.
		level.AddAgent("Bystander", { 5.0f, 0.0f, 2.0f });
		NavigationSystem& navigation = level.Play();
		navigation.SetDestination(agent, { 0.0f, 0.0f, -6.0f });
		// 12.3 m, of which speeding up costs a third of a second. Keeping clear of the door frame too, it would come to -3.2.
		level.Run(1.8f);
		CHECK(level.PositionOf(agent).z < -4.5f);
	}

	TEST_CASE("Goals beside walls and off the mesh are reached as far as the ground goes")
	{
		Level level(true);
		Entity beside = level.AddAgent("Beside", { -5.0f, 0.0f, 4.0f });
		Entity inside = level.AddAgent("Inside", { 0.0f, 0.0f, 4.0f }, true);
		NavigationSystem& navigation = level.Play();
		navigation.SetDestination(beside, { -5.0f, 0.0f, 1.15f });
		navigation.SetDestination(inside, { 0.0f, 0.0f, 0.4f });
		level.Run(3.0f);
		CHECK(level.StateOf(beside) == NavAgentState::Arrived);
		CHECK(LevelDistance(level.PositionOf(beside), { -5.0f, 0.0f, 1.15f }) < 0.3f);
		CHECK(level.StateOf(inside) == NavAgentState::Arrived);
		CHECK(LevelDistance(level.PositionOf(inside), { 0.0f, 0.0f, 1.1f }) < 0.3f);
	}

	TEST_CASE("An agent goes as near as it can, and on when a way opens")
	{
		Level level(true);
		Entity door = level.AddBox("Door", { 8.0f, 1.0f, 0.0f }, { 4.0f, 2.0f, 1.0f });
		Entity agent = level.AddAgent("Agent", { 2.0f, 0.0f, 4.0f });
		Entity lost = level.AddAgent("Lost", { 40.0f, 0.0f, 0.0f });
		NavigationSystem& navigation = level.Play();
		const glm::vec3 goal(2.0f, 0.0f, -4.0f);
		navigation.SetDestination(agent, goal);
		navigation.SetDestination(lost, goal);
		level.Run(3.0f);
		CHECK(level.StateOf(agent) == NavAgentState::Blocked);
		CHECK(LevelDistance(level.PositionOf(agent), { 2.0f, 0.0f, 1.1f }) < 0.4f);
		CHECK(level.StateOf(lost) == NavAgentState::Blocked);
		CHECK(level.PositionOf(lost) == glm::vec3(40.0f, 0.0f, 0.0f));
		level.Run(1.5f);
		CHECK(level.StateOf(agent) == NavAgentState::Blocked);

		level.World.DestroyEntity(door);
		std::string error;
		REQUIRE(navigation.Bake(level.Mesh, error));
		level.Run(8.0f);
		CHECK(level.StateOf(agent) == NavAgentState::Arrived);
		CHECK(LevelDistance(level.PositionOf(agent), goal) < 0.15f);
		// Put onto the ground, it goes too.
		lost.GetTransform().Translation = { 0.0f, 0.0f, -8.0f };
		level.Run(4.0f);
		CHECK(level.StateOf(lost) == NavAgentState::Arrived);
		// Off the mesh there is nowhere to go.
		navigation.SetDestination(agent, { 0.0f, 0.0f, 60.0f });
		level.Run(0.1f);
		CHECK(level.StateOf(agent) == NavAgentState::Blocked);
	}

	TEST_CASE("Chasing what moves works from one frame to the next")
	{
		Level level(true);
		Entity hunter = level.AddAgent("Hunter", { -6.0f, 0.0f, 3.0f });
		auto& settings = hunter.GetComponent<NavAgentComponent>();
		settings.StoppingDistance = 1.5f;
		settings.Speed = 5.0f;
		NavigationSystem& navigation = level.Play();
		glm::vec3 prey(-6.0f, 0.0f, -3.0f);
		for (int i = 0; i < 360; i++)
		{
			prey.x += 2.0f * Step;
			navigation.SetDestination(hunter, prey);
			level.World.OnUpdate(Step);
		}
		CHECK(LevelDistance(level.PositionOf(hunter), prey) < 1.7f);
		// Beside a target that rests it has arrived, seen from a script too.
		level.Run(1.0f);
		for (int i = 0; i < 30; i++)
		{
			navigation.SetDestination(hunter, prey);
			CHECK(level.StateOf(hunter) == NavAgentState::Arrived);
			level.World.OnUpdate(Step);
		}
		prey.x -= 4.0f;
		navigation.SetDestination(hunter, prey);
		CHECK(level.StateOf(hunter) == NavAgentState::Moving);
		// Far jumps are searched for anew.
		navigation.SetDestination(hunter, { -6.0f, 0.0f, 3.0f });
		level.Run(0.2f);
		navigation.SetDestination(hunter, { -6.0f, 0.0f, 6.0f });
		level.Run(8.0f);
		CHECK(LevelDistance(level.PositionOf(hunter), { -6.0f, 0.0f, 6.0f }) < 1.6f);
	}

	TEST_CASE("Stopping, disabling and removing end the walk")
	{
		Level level;
		Entity walker = level.AddAgent("Walker", { -8.0f, 0.0f, 0.0f }, true);
		NavigationSystem& navigation = level.Play();
		const glm::vec3 goal(8.0f, 0.0f, 0.0f);
		const auto moves = [&] {
			level.Run(0.2f);
			const glm::vec3 before = level.PositionOf(walker);
			level.Run(0.2f);
			return LevelDistance(level.PositionOf(walker), before) > 0.05f;
		};
		navigation.SetDestination(walker, goal);
		CHECK(moves());
		navigation.Stop(walker);
		CHECK(level.StateOf(walker) == NavAgentState::Idle);
		CHECK_FALSE(moves());
		// Free to be moved by others from then on.
		level.World.GetPhysicsWorld()->MoveCharacter(walker, { 2.0f, 0.0f, 0.0f });
		CHECK(moves());
		level.World.GetPhysicsWorld()->MoveCharacter(walker, glm::vec3(0.0f));
		navigation.SetDestination(walker, goal);
		CHECK(moves());
		walker.GetComponent<NavAgentComponent>().Enabled = false;
		CHECK_FALSE(moves());
		walker.GetComponent<NavAgentComponent>().Enabled = true;
		CHECK(moves());
		walker.RemoveComponent<NavAgentComponent>();
		CHECK_FALSE(moves());
		walker.AddComponent<NavAgentComponent>();
		CHECK_FALSE(moves());
		navigation.SetDestination(walker, goal);
		level.World.SetTimeScale(0.0f);
		CHECK_FALSE(moves());
		level.World.SetTimeScale(1.0f);
		level.World.DestroyEntity(walker);
		level.Run(0.1f);
		DebugDraw::Clear();
		navigation.DrawDebug();
		CHECK(DebugDraw::GetLineCount() > 0);
		DebugDraw::Clear();
	}

	TEST_CASE("Origins above the feet, parents, and bodies that cannot walk")
	{
		Level level;
		Entity parent = level.World.CreateEntity("Parent");
		parent.GetTransform().Translation = { 1.0f, 0.0f, 0.0f };
		parent.GetTransform().SetRotationEuler({ 0.0f, glm::radians(90.0f), 0.0f });
		parent.GetTransform().Scale = glm::vec3(2.0f);
		Entity child = level.AddAgent("Child", { -4.0f, 1.0f, 0.0f });
		child.GetComponent<NavAgentComponent>().BaseOffset = 1.0f;
		REQUIRE(level.World.SetParent(child, parent));
		Entity crate = level.AddAgent("Crate", { 0.0f, 0.5f, 5.0f });
		crate.AddComponent<BoxColliderComponent>();
		crate.AddComponent<RigidBodyComponent>().Type = RigidBodyType::Dynamic;
		NavigationSystem& navigation = level.Play();
		const uint64_t since = Log::GetHistory().GetTotalCount();
		navigation.SetDestination(child, { 4.0f, 0.0f, 0.0f });
		navigation.SetDestination(crate, { 4.0f, 0.0f, 5.0f });
		level.Run(1.0f);
		const glm::mat4 world = level.World.GetWorldTransform(child);
		CHECK(glm::dot(glm::normalize(-glm::vec3(world[2])), glm::vec3(1.0f, 0.0f, 0.0f)) > 0.99f);
		CHECK(glm::length(glm::vec3(world[0])) == doctest::Approx(1.0f));
		level.Run(3.0f);
		CHECK(LevelDistance(level.PositionOf(child), { 4.0f, 0.0f, 0.0f }) < 0.15f);
		CHECK(level.PositionOf(child).y == doctest::Approx(1.05f).epsilon(0.06));
		CHECK(LevelDistance(level.PositionOf(crate), { 0.0f, 0.0f, 5.0f }) < 0.01f);
		CHECK(SueviteTest::CountLogMessages(since, "'Crate' cannot walk") == 1);
	}

	TEST_CASE("Long frames and short ones lead to the same place")
	{
		for (const float step : { 1.0f / 240.0f, 0.1f, 0.4f })
		{
			CAPTURE(step);
			Level level(true);
			Entity agent = level.AddAgent("Agent", { -5.0f, 0.0f, 4.0f });
			NavigationSystem& navigation = level.Play();
			navigation.SetDestination(agent, { -5.0f, 0.0f, -4.0f });
			level.Run(4.0f, step);
			CHECK(navigation.GetStatus(agent).RemainingDistance == doctest::Approx(11.0f).epsilon(0.15));
			level.Run(6.0f, step);
			CHECK(level.StateOf(agent) == NavAgentState::Arrived);
		}
	}

	TEST_CASE("An agent and a baked mesh end with their components")
	{
		TempProject project("NavigationReload");
		Level level;
		level.AddAgent("Agent", { -5.0f, 0.0f, 0.0f });
		const std::string path = "Assets/Scenes/Level.bscene";
		project.WriteFile(path, SceneSerializer::SerializeScene(level.World).dump());
		level.World.OnRuntimeStart();
		NavigationSystem& navigation = *level.World.GetNavigationSystem();
		std::string error;
		REQUIRE_MESSAGE(navigation.Bake(level.Mesh, error), error);
		Entity agent = level.World.FindEntityByName("Agent");
		navigation.SetDestination(agent, { 5.0f, 0.0f, 0.0f });
		level.Run(0.5f);
		REQUIRE(navigation.GetStatus(agent).State == NavAgentState::Moving);

		// Taken off and put back between two updates.
		agent.RemoveComponent<NavAgentComponent>();
		agent.AddComponent<NavAgentComponent>();
		CHECK(navigation.GetStatus(agent).State == NavAgentState::Idle);
		const glm::vec3 stopped = agent.GetTransform().Translation;
		level.Run(0.5f);
		CHECK(LevelDistance(agent.GetTransform().Translation, stopped) < 0.01f);

		// The same scene again has the same UUIDs.
		navigation.SetDestination(agent, { 5.0f, 0.0f, 0.0f });
		level.Run(0.5f);
		REQUIRE_MESSAGE(level.World.RequestLoad(path, error), error);
		level.Run(0.5f);
		agent = level.World.FindEntityByName("Agent");
		REQUIRE(agent);
		CHECK_FALSE(navigation.GetStatus(agent).Destination);
		CHECK(LevelDistance(agent.GetTransform().Translation, { -5.0f, 0.0f, 0.0f }) < 0.01f);
		CHECK(navigation.GetMeshes().GetMeshes().empty());
		level.World.OnRuntimeStop();
	}

	TEST_CASE("A script can tear a wall down and bake in the same frame")
	{
		TempProject project("NavigationRebuild");
		project.WriteFile("Assets/Scripts/Rebuild.lua", "local S = {} function S:OnUpdate() if self.Done then return end self.Done = true Scene.FindEntityByName('Wall'):Destroy() assert(Navigation.Bake(Scene.FindEntityByName('Mesh'))) end return S");
		Level level(true);
		level.World.CreateEntity("Script").AddComponent<ScriptComponent>().Script = "Assets/Scripts/Rebuild.lua";
		level.World.OnRuntimeStart();
		level.World.OnUpdate(Step);
		const auto way = level.World.GetNavigationSystem()->GetMeshes().FindPath({ -5.0f, 0.0f, 4.0f }, { -5.0f, 0.0f, -4.0f });
		REQUIRE(way);
		CHECK(way->Length < 8.5f);
	}

	TEST_CASE("Lua sends agents, asks for ways and bakes levels it built")
	{
		Level level(true);
		level.AddAgent("Agent", { -5.0f, 0.0f, 4.0f });
		level.World.CreateEntity("Plain");
		level.World.OnRuntimeStart();
		const auto eval = [&](const std::string& code) { return SueviteTest::Eval(level.World, code); };
		CHECK(eval("return Navigation.FindPath(Vec3(0, 0, 4), Vec3(1, 0, 4))") == "nil");
		CHECK(eval("return Navigation.RandomPoint()") == "nil");
		CHECK(eval("return (Navigation.Bake(Scene.FindEntityByName('Mesh')))") == "true");
		CHECK(eval("local p = Navigation.FindPath(Vec3(-5, 0, 4), Vec3(-5, 0, -4)); return p.Complete and #p.Points >= 4 and p.Length > 23") == "true");
		CHECK(eval("local p = Navigation.FindNearest(Vec3(2, 0.2, 4)); return math.abs(p.x - 2) < 0.01 and p.y < 0.2") == "true");
		CHECK(eval("return Navigation.FindNearest(Vec3(2, 3, 4), { MaxDistance = 1 })") == "nil");
		CHECK(eval("local h = Navigation.Raycast(Vec3(-5, 0, 4), Vec3(-5, 0, -4)); return h.Hit and h.Normal.z > 0.9 and h.Point.z > 0.9") == "true");
		CHECK(eval("return Navigation.RandomPoint() ~= nil and Navigation.RandomPoint(Vec3(0, 0, 4), 2) ~= nil") == "true");
		CHECK(eval("return Scene.FindEntityByName('Agent'):GetNavigationStatus().State") == "Idle");
		CHECK(eval("local a = Scene.FindEntityByName('Agent'); a:NavigateTo(Vec3(-5, 0, 7)); local s = a:GetNavigationStatus(); return s.State .. s.Destination.z") == "Moving7.0");
		level.Run(0.5f);
		CHECK(eval("local s = Scene.FindEntityByName('Agent'):GetNavigationStatus(); return s.RemainingDistance > 1 and #s.Path == 2 and s.Velocity.z > 1") == "true");
		CHECK(eval("Scene.FindEntityByName('Agent'):StopNavigation(); return Scene.FindEntityByName('Agent'):GetNavigationStatus().Destination") == "nil");
		CHECK(eval("Navigation.Draw(); return true") == "true");
		CHECK(DebugDraw::GetLineCount() > 0);
		CHECK(eval("Scene.FindEntityByName('Floor'):Destroy(); Scene.FindEntityByName('Wall'):Destroy(); local ok, why = Navigation.Bake(Scene.FindEntityByName('Mesh')); return tostring(ok) .. why").starts_with("falsethe NavMesh of 'Mesh': "));
		const std::pair<const char*, const char*> errors[] = {
			{ "Scene.FindEntityByName('Plain'):NavigateTo(Vec3(0, 0, 0))", "needs the NavAgent component" },
			{ "Scene.FindEntityByName('Plain'):StopNavigation()", "needs the NavAgent component" },
			{ "Scene.FindEntityByName('Agent'):NavigateTo(Vec3(0 / 0, 0, 0))", "destination must be finite" },
			{ "Navigation.Bake(Scene.FindEntityByName('Plain'))", "needs the NavMesh component" },
			{ "Navigation.FindPath(Vec3(0, 0, 0), Vec3(0, 0, 0), { Radius = 1 })", "unknown navigation option 'Radius'" },
			{ "Navigation.FindPath(Vec3(0, 0, 0), Vec3(0, 0, 0), { MaxDistance = 'far' })", "'MaxDistance' must be a number" },
			{ "Navigation.FindPath(Vec3(0, 0, 0), Vec3(0, 0, 0), 5)", "must be a table" },
			{ "Navigation.RandomPoint(Vec3(0, 0, 0))", "radius must be a positive number" },
			{ "Navigation.RandomPoint(5)", "center must be a Vec3" },
		};
		SueviteTest::CheckLuaErrors(*level.World.GetScriptEngine(), errors);
		level.World.OnRuntimeStop();
	}
}

TEST_SUITE("NavigationCommands")
{
	TEST_CASE("navigation.bake writes meshes that commands, validation and Play use")
	{
		TempProject project("NavigationCommands");
		AutomationSession session;
		CommandRegistry commands;
		const auto run = [&](const std::string& command, const nlohmann::json& params = nlohmann::json::object()) { return commands.HandleRequest(session, { { "command", command }, { "params", params } }); };
		const auto result = [&](const std::string& command, const nlohmann::json& params = nlohmann::json::object()) {
			const nlohmann::json reply = run(command, params);
			REQUIRE_MESSAGE(reply["ok"].get<bool>(), reply.dump());
			return reply["result"];
		};
		const auto fails = [&](const std::string& command, const nlohmann::json& params, const std::string& reason) {
			const nlohmann::json reply = run(command, params);
			CHECK_FALSE(reply["ok"].get<bool>());
			CHECK_MESSAGE(Contains(reply.dump(), reason), reply.dump());
		};
		result("scene.new", { { "empty", true } });
		fails("navigation.bake", nlohmann::json::object(), "save the scene first");
		result("scene.save", { { "path", "Assets/Scenes/Hall.bscene" } });
		fails("navigation.bake", nlohmann::json::object(), "no enabled NavMesh");
		result("entity.create", { { "name", "Floor" }, { "components", { { "Transform", { { "Translation", { 0, -0.5, 0 } } } }, { "RigidBody", nlohmann::json::object() }, { "BoxCollider", { { "HalfExtents", { 10, 0.5, 10 } } } } } } });
		const uint64_t id = result("entity.create", { { "name", "Mesh" }, { "components", { { "NavMesh", { { "Size", { 20, 4, 20 } } } } } } })["id"].get<uint64_t>();
		result("entity.create", { { "name", "Agent" }, { "components", { { "NavAgent", nlohmann::json::object() } } } });
		CHECK(Contains(result("navigation.info")["meshes"][0]["problem"].get<std::string>(), "not baked"));
		fails("navigation.path", { { "from", { 0, 0, 0 } }, { "to", { 5, 0, 0 } } }, "no enabled, baked NavMesh");
		fails("navigation.bake", { { "entity", "Floor" } }, "has no NavMesh");

		const nlohmann::json baked = result("navigation.bake");
		const std::string path = "Assets/Scenes/Hall_Navigation/" + std::to_string(id) + ".bnavmesh";
		REQUIRE(baked["meshes"].size() == 1);
		CHECK(baked["meshes"][0]["path"] == path);
		CHECK(baked["meshes"][0]["area"].get<float>() > 300.0f);
		CHECK(session.IsDirty());
		result("scene.save");
		CHECK(result("navigation.info")["meshes"][0]["problem"].is_null());
		CHECK_FALSE(result("navigation.info").contains("agents"));
		CHECK_FALSE(Contains(run("project.validate").dump(), "NavMesh"));
		const nlohmann::json way = result("navigation.path", { { "from", { -5, 0, 0 } }, { "to", { 5, 0, 0 } } });
		CHECK(way["complete"] == true);
		CHECK(way["points"].size() == 2);
		CHECK(way["length"].get<float>() == doctest::Approx(10.0f).epsilon(0.01));
		fails("navigation.path", { { "from", { 0, 90, 0 } }, { "to", { 5, 0, 0 } } }, "from ground that agents reach");
		fails("navigation.path", { { "from", { 1e300, 0, 0 } }, { "to", { 5, 0, 0 } } }, "must be in");

		result("play.start");
		fails("navigation.bake", nlohmann::json::object(), "stop Play");
		CHECK(result("navigation.info")["agents"][0]["state"] == "Idle");
		CHECK(result("navigation.path", { { "from", { -5, 0, 0 } }, { "to", { 5, 0, 0 } } })["complete"] == true);
		result("lua.exec", { { "code", "Navigation.Bake(Scene.FindEntityByName('Mesh'))" } });
		result("component.set", { { "entity", "Mesh" }, { "component", "NavMesh" }, { "data", { { "Mesh", "" } } } });
		CHECK(result("navigation.info")["meshes"][0]["problem"].is_null());
		result("play.stop");

		// A wall that came later.
		result("entity.create", { { "name", "Wall" }, { "components", { { "RigidBody", nlohmann::json::object() }, { "BoxCollider", { { "HalfExtents", { 1, 1, 1 } } } } } } });
		CHECK(Contains(result("navigation.info")["meshes"][0]["problem"].get<std::string>(), "out of date"));
		result("scene.save");
		CHECK(Contains(run("project.validate").dump(), "the NavMesh of 'Mesh' is out of date"));
		result("navigation.bake", { { "entity", id } });
		CHECK(result("navigation.path", { { "from", { -5, 0, 0 } }, { "to", { 5, 0, 0 } } })["points"].size() > 2);

		result("asset.move", { { "from", path }, { "to", "Assets/Hall.bnavmesh" } });
		CHECK(session.GetEditScene()->GetEntityByUUID(id).GetComponent<NavMeshComponent>().Mesh == "Assets/Hall.bnavmesh");
		project.WriteFile("Assets/Hall.bnavmesh", "nonsense");
		AssetManager::Reload("Assets/Hall.bnavmesh");
		CHECK(Contains(run("project.validate").dump(), "not a navigation mesh file"));
		CHECK(Contains(result("navigation.info")["meshes"][0]["problem"].get<std::string>(), "cannot be loaded"));
	}
}
