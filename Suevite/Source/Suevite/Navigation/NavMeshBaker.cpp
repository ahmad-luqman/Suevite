#include "Suevite/Navigation/NavMeshBaker.h"

#include "Suevite/Core/JobSystem.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Core/Profiler.h"
#include "Suevite/Physics/StaticPhysicsShapes.h"
#include "Suevite/Renderer/IrradianceVolumes.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <Recast.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

namespace Suevite {

	namespace {

		// In cells: areas smaller than this are dropped, and regions smaller than the second joined to their neighbors.
		constexpr int MinRegionCells = 8 * 8;
		constexpr int MergeRegionCells = 20 * 20;
		// How far a polygon's edge may leave the outline it simplifies, in cells, and the longest edge along a wall, in meters.
		constexpr float MaxOutlineError = 1.3f;
		// Rarely, an outline makes a polygon without any width, which rays cannot cross. Another one of nearly the same shape does not.
		constexpr float OutlineErrors[] = { MaxOutlineError, 1.2f, 1.1f, 1.0f, 0.9f, 0.7f };
		constexpr float MaxEdgeLength = 12.0f;
		// How often the ground's height is sampled, and how far the triangles may be from it, in cells.
		constexpr float DetailSampleCells = 6.0f;
		constexpr float MaxDetailError = 1.0f;

		template<auto Free>
		struct RecastDeleter
		{
			template<typename T>
			void operator()(T* object) const
			{
				Free(object);
			}
		};
		using HeightfieldPtr = std::unique_ptr<rcHeightfield, RecastDeleter<rcFreeHeightField>>;
		using CompactHeightfieldPtr = std::unique_ptr<rcCompactHeightfield, RecastDeleter<rcFreeCompactHeightfield>>;
		using ContourSetPtr = std::unique_ptr<rcContourSet, RecastDeleter<rcFreeContourSet>>;
		using PolyMeshPtr = std::unique_ptr<rcPolyMesh, RecastDeleter<rcFreePolyMesh>>;
		using PolyMeshDetailPtr = std::unique_ptr<rcPolyMeshDetail, RecastDeleter<rcFreePolyMeshDetail>>;

		NavMeshData::AgentSettings GetSettings(const NavMeshComponent& component)
		{
			return { component.AgentRadius, component.AgentHeight, component.MaxSlope, component.StepHeight, component.CellSize };
		}

		// The box in meters along the entity's axes.
		glm::vec3 GetBoxSize(const NavMeshComponent& component, const glm::mat4& world)
		{
			return component.Size * glm::vec3(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
		}

		// Cells beyond a tile that shape its ground: walls that agents keep clear of, and room for the outline.
		int GetBorder(const NavMeshData::AgentSettings& agent)
		{
			return static_cast<int>(std::ceil(agent.AgentRadius / agent.CellSize - 1e-3f)) + 3;
		}

		uint32_t GetLayerMask(const PhysicsLayers& layers, const NavMeshComponent& component)
		{
			return layers.GetCollisionMask(layers.Find(component.Layer).value_or(0));
		}

		StaticGeometry CollectGeometry(const StaticPhysicsShapes& shapes, const NavMeshComponent& component, const glm::mat4& frame, const glm::vec3& size, bool triangles)
		{
			const float border = static_cast<float>(GetBorder(GetSettings(component))) * component.CellSize;
			return shapes.CollectGeometry(frame, size * 0.5f + glm::vec3(border, 0.0f, border), GetLayerMask(shapes.GetLayers(), component), triangles);
		}

		// Everything a tile's job reads. Triangles are listed for each tile they reach.
		struct BakeInput
		{
			const NavMeshData& Mesh;
			const StaticGeometry& Geometry;
			std::vector<std::vector<uint32_t>> TileTriangles;
		};

		// Turns cells whose ground lies inside a solid into walls: Recast sees surfaces only, and takes the floor under a wall
		// for a room.
		void CloseSolids(const StaticGeometry& geometry, rcCompactHeightfield& field)
		{
			for (size_t solid = 0; solid < geometry.GetSolidCount(); solid++)
			{
				const AABB& bounds = geometry.GetSolidBounds(solid);
				const int minX = std::max(0, static_cast<int>(std::floor((bounds.Min.x - field.bmin[0]) / field.cs)));
				const int maxX = std::min(field.width - 1, static_cast<int>(std::floor((bounds.Max.x - field.bmin[0]) / field.cs)));
				const int minZ = std::max(0, static_cast<int>(std::floor((bounds.Min.z - field.bmin[2]) / field.cs)));
				const int maxZ = std::min(field.height - 1, static_cast<int>(std::floor((bounds.Max.z - field.bmin[2]) / field.cs)));
				for (int z = minZ; z <= maxZ; z++)
					for (int x = minX; x <= maxX; x++)
					{
						const rcCompactCell& cell = field.cells[x + z * field.width];
						for (uint32_t span = cell.index, end = span + cell.count; span < end; span++)
						{
							// A cell above the ground, which is rounded up: a body's own top is not inside it.
							const glm::vec3 point(field.bmin[0] + (static_cast<float>(x) + 0.5f) * field.cs, field.bmin[1] + static_cast<float>(field.spans[span].y + 1) * field.ch, field.bmin[2] + (static_cast<float>(z) + 0.5f) * field.cs);
							if (field.areas[span] != RC_NULL_AREA && point.y >= bounds.Min.y && point.y <= bounds.Max.y && geometry.SolidContains(solid, point))
								field.areas[span] = RC_NULL_AREA;
						}
					}
			}
		}

		// Tiles are whole, so the last ones reach past the box.
		void ClipToBox(const NavMeshData& mesh, rcCompactHeightfield& field)
		{
			const float maxX = mesh.Size.x * 0.5f, maxZ = mesh.Size.z * 0.5f;
			for (int z = 0; z < field.height; z++)
				for (int x = 0; x < field.width; x++)
				{
					if (field.bmin[0] + (static_cast<float>(x) + 0.5f) * field.cs < maxX && field.bmin[2] + (static_cast<float>(z) + 0.5f) * field.cs < maxZ)
						continue;
					const rcCompactCell& cell = field.cells[x + z * field.width];
					std::fill_n(field.areas + cell.index, cell.count, static_cast<uint8_t>(RC_NULL_AREA));
				}
		}

		constexpr const char* NoMemory = "out of memory";

		// Fills the tile with the ground's polygons. Returns the problem, or empty.
		std::string TraceTile(const NavMeshData& mesh, rcCompactHeightfield& field, float outlineError, NavMeshData::Tile& tile)
		{
			rcContext context(false);
			const float cs = mesh.Agent.CellSize, ch = mesh.GetCellHeight();
			tile = { .X = tile.X, .Z = tile.Z };
			ContourSetPtr contours(rcAllocContourSet());
			if (!contours || !rcBuildContours(&context, field, outlineError, static_cast<int>(MaxEdgeLength / cs), *contours))
				return NoMemory;
			if (contours->nconts == 0)
				return {};
			PolyMeshPtr polygons(rcAllocPolyMesh());
			if (!polygons || !rcBuildPolyMesh(&context, *contours, static_cast<int>(NavMeshData::PolygonVertices), *polygons))
				return "its outline is too complex";
			if (polygons->npolys == 0)
				return {};
			PolyMeshDetailPtr detail(rcAllocPolyMeshDetail());
			if (!detail || !rcBuildPolyMeshDetail(&context, *polygons, field, DetailSampleCells * cs, MaxDetailError * ch, *detail))
				return NoMemory;

			tile.Vertices.resize(static_cast<size_t>(polygons->nverts));
			for (size_t i = 0; i < tile.Vertices.size(); i++)
				tile.Vertices[i] = { polygons->verts[i * 3], polygons->verts[i * 3 + 1], polygons->verts[i * 3 + 2] };
			for (size_t i = 0; i < static_cast<size_t>(polygons->npolys); i++)
			{
				NavMeshData::Polygon& polygon = tile.Polygons.emplace_back();
				const unsigned short* source = polygons->polys + i * NavMeshData::PolygonVertices * 2;
				std::copy_n(source, NavMeshData::PolygonVertices, polygon.Vertices.begin());
				std::copy_n(source + NavMeshData::PolygonVertices, NavMeshData::PolygonVertices, polygon.Neighbors.begin());
				// Recast leaves other bits set in an edge that is on no side of the tile.
				for (uint16_t& neighbor : polygon.Neighbors)
					if (neighbor >= NavMeshData::TileEdge)
						neighbor = (neighbor & 0xf) < 4 ? static_cast<uint16_t>(NavMeshData::TileEdge | (neighbor & 0xf)) : NavMeshData::None;
				// Its vertices begin with the polygon's own.
				const unsigned int* part = detail->meshes + i * 4;
				const uint32_t own = polygon.GetVertexCount();
				polygon.DetailVertices = static_cast<uint8_t>(part[1] - own);
				polygon.DetailTriangles = static_cast<uint8_t>(part[3]);
				for (uint32_t vertex = part[0] + own; vertex < part[0] + part[1]; vertex++)
				{
					const float* position = detail->verts + size_t{ vertex } * 3;
					tile.DetailVertices.emplace_back(position[0], position[1], position[2]);
				}
				for (uint32_t triangle = part[2]; triangle < part[2] + part[3]; triangle++)
				{
					const unsigned char* values = detail->tris + size_t{ triangle } * 4;
					tile.DetailTriangles.push_back({ values[0], values[1], values[2], values[3] });
				}
			}
			return mesh.ValidateTile(tile);
		}

		// Fills the tile, leaving it without polygons where nothing can be stood on. Returns the problem, or empty.
		std::string BakeTile(const BakeInput& input, const std::vector<uint32_t>& triangles, NavMeshData::Tile& tile)
		{
			SV_PROFILE_SCOPE("Navigation tile");
			const NavMeshData& mesh = input.Mesh;
			const NavMeshData::AgentSettings& agent = mesh.Agent;
			const float cs = agent.CellSize, ch = mesh.GetCellHeight();
			const int border = GetBorder(agent);
			const int size = static_cast<int>(NavMeshData::TileCells) + border * 2;
			const int walkableHeight = static_cast<int>(std::ceil(agent.AgentHeight / ch - 1e-3f));
			const int walkableClimb = static_cast<int>(std::floor(agent.StepHeight / ch + 1e-3f));
			const int walkableRadius = border - 3;
			const glm::vec3 margin = glm::vec3(static_cast<float>(border), 0.0f, static_cast<float>(border)) * cs;
			const glm::vec3 low = mesh.GetTileMin(tile) - margin;
			const glm::vec3 high = mesh.GetTileMin(tile) + glm::vec3(mesh.GetTileSize(), mesh.Size.y, mesh.GetTileSize()) + margin;

			rcContext context(false);
			HeightfieldPtr solid(rcAllocHeightfield());
			if (!solid || !rcCreateHeightfield(&context, *solid, size, size, &low.x, &high.x, cs, ch))
				return NoMemory;
			// A slope at the very limit counts, whatever rounding made of it.
			const float minUp = std::cos(glm::radians(agent.MaxSlope)) - 1e-3f;
			for (const uint32_t triangle : triangles)
			{
				const glm::vec3* corners = &input.Geometry.GetTriangles()[size_t{ triangle } * 3];
				const glm::vec3 normal = glm::cross(corners[1] - corners[0], corners[2] - corners[0]);
				const bool walkable = normal.y > 0.0f && normal.y >= minUp * glm::length(normal);
				if (!rcRasterizeTriangle(&context, &corners[0].x, &corners[1].x, &corners[2].x, walkable ? RC_WALKABLE_AREA : RC_NULL_AREA, *solid, walkableClimb))
					return NoMemory;
			}
			rcFilterLowHangingWalkableObstacles(&context, walkableClimb, *solid);
			rcFilterLedgeSpans(&context, walkableHeight, walkableClimb, *solid);
			rcFilterWalkableLowHeightSpans(&context, walkableHeight, *solid);

			CompactHeightfieldPtr field(rcAllocCompactHeightfield());
			if (!field || !rcBuildCompactHeightfield(&context, walkableHeight, walkableClimb, *solid, *field))
				return NoMemory;
			solid.reset();
			CloseSolids(input.Geometry, *field);
			if (!rcErodeWalkableArea(&context, walkableRadius, *field))
				return NoMemory;
			ClipToBox(mesh, *field);
			if (!rcBuildDistanceField(&context, *field) || !rcBuildRegions(&context, *field, border, MinRegionCells, MergeRegionCells))
				return NoMemory;

			std::string problem;
			for (const float outlineError : OutlineErrors)
				if (problem = TraceTile(mesh, *field, outlineError, tile); problem.empty())
					return {};
			return problem + "; use larger cells";
		}

		Ref<const NavMeshData> Bake(const StaticPhysicsShapes& shapes, Entity entity, std::string& outError)
		{
			SV_PROFILE_SCOPE("Navigation bake");
			const auto& component = entity.GetComponent<NavMeshComponent>();
			const auto fail = [&](const std::string& reason) {
				outError = fmt::format("the NavMesh of '{}': {}", entity.GetName(), reason);
				return nullptr;
			};
			const glm::mat4 world = entity.GetScene()->GetWorldTransform(entity);
			const auto frame = GetVolumeFrame(world);
			if (!frame)
				return fail("its transform cannot place a box");
			if (const std::string problem = ValidateNavMesh(component); !problem.empty())
				return fail(problem);
			auto mesh = CreateRef<NavMeshData>();
			mesh->Agent = GetSettings(component);
			mesh->Size = GetBoxSize(component, world);
			if (const std::string problem = NavMeshData::ValidateGrid(mesh->Size, mesh->Agent); !problem.empty())
				return fail("it has " + problem);

			const StaticGeometry geometry = CollectGeometry(shapes, component, *frame, mesh->Size, true);
			mesh->SourceHash = geometry.GetHash();
			const glm::uvec2 counts = mesh->GetTileCounts();
			std::vector<NavMeshData::Tile> tiles(size_t{ counts.x } * counts.y);
			for (uint32_t i = 0; i < tiles.size(); i++)
			{
				tiles[i].X = i % counts.x;
				tiles[i].Z = i / counts.x;
			}
			BakeInput input{ *mesh, geometry, std::vector<std::vector<uint32_t>>(tiles.size()) };
			const float tileSize = mesh->GetTileSize();
			const float border = static_cast<float>(GetBorder(mesh->Agent)) * mesh->Agent.CellSize;
			const std::vector<glm::vec3>& corners = geometry.GetTriangles();
			for (size_t triangle = 0; triangle < corners.size() / 3; triangle++)
			{
				AABB bounds;
				for (size_t corner = 0; corner < 3; corner++)
					bounds.Expand(corners[triangle * 3 + corner]);
				const auto tileOf = [&](float place, float size, uint32_t count) { return std::clamp((place + size * 0.5f) / tileSize, -1.0f, static_cast<float>(count)); };
				const int minX = std::max(0, static_cast<int>(std::floor(tileOf(bounds.Min.x - border, mesh->Size.x, counts.x))));
				const int maxX = std::min(static_cast<int>(counts.x) - 1, static_cast<int>(std::floor(tileOf(bounds.Max.x + border, mesh->Size.x, counts.x))));
				const int minZ = std::max(0, static_cast<int>(std::floor(tileOf(bounds.Min.z - border, mesh->Size.z, counts.y))));
				const int maxZ = std::min(static_cast<int>(counts.y) - 1, static_cast<int>(std::floor(tileOf(bounds.Max.z + border, mesh->Size.z, counts.y))));
				for (int z = minZ; z <= maxZ; z++)
					for (int x = minX; x <= maxX; x++)
						input.TileTriangles[static_cast<size_t>(z) * counts.x + static_cast<size_t>(x)].push_back(static_cast<uint32_t>(triangle));
			}

			std::vector<std::string> problems(tiles.size());
			const bool ran = JobSystem::Get().ParallelFor(static_cast<uint32_t>(tiles.size()), 1, [&](uint32_t begin, uint32_t end) {
				for (uint32_t i = begin; i < end; i++)
					if (!input.TileTriangles[i].empty())
						problems[i] = BakeTile(input, input.TileTriangles[i], tiles[i]);
			});
			if (!ran)
				return fail("a job failed (see the log)");
			for (size_t i = 0; i < tiles.size(); i++)
			{
				if (!problems[i].empty())
					return fail(fmt::format("the tile at {}, {}: {}", tiles[i].X, tiles[i].Z, problems[i]));
				if (!tiles[i].Polygons.empty())
					mesh->Tiles.push_back(std::move(tiles[i]));
			}
			if (mesh->Tiles.empty())
				return fail(corners.empty() ? "there are no static colliders in its box (RigidBody of Type Static with a collider)" : "agents can stand nowhere in its box");
			if (const std::string problem = mesh->ValidateTiles(); !problem.empty())
				return fail(problem);
			return mesh;
		}

	}

	std::string ValidateNavMesh(const NavMeshComponent& component)
	{
		using Limits = NavMeshComponent;
		const auto within = [](const char* field, float value, float low, float high) {
			// Written so that what is not a number fails too.
			return value >= low && value <= high ? std::string() : fmt::format("{} must be {} to {} (got {})", field, low, high, value);
		};
		for (glm::length_t axis = 0; axis < 3; axis++)
			if (std::string problem = within("Size", component.Size[axis], 0.01f, Limits::MaxSize); !problem.empty())
				return problem;
		for (std::string problem : { within("AgentRadius", component.AgentRadius, 0.0f, Limits::MaxAgentRadius), within("AgentHeight", component.AgentHeight, 0.01f, Limits::MaxAgentHeight), within("MaxSlope", component.MaxSlope, 0.0f, Limits::MaxSlopeLimit), within("StepHeight", component.StepHeight, 0.0f, Limits::MaxAgentHeight), within("CellSize", component.CellSize, Limits::MinCellSize, Limits::MaxCellSize) })
			if (!problem.empty())
				return problem;
		return {};
	}

	Ref<const NavMeshData> BakeNavMesh(Scene& scene, Entity entity, std::string& outError)
	{
		const StaticPhysicsShapes shapes(scene);
		return Bake(shapes, entity, outError);
	}

	std::optional<std::vector<BakedNavMesh>> BakeNavMeshes(Scene& scene, std::string& outError)
	{
		const StaticPhysicsShapes shapes(scene);
		std::map<UUID, Entity> entities;
		for (auto [handle, component] : scene.GetAllEntitiesWith<NavMeshComponent>().each())
			if (const Entity entity(handle, &scene); component.Enabled)
				entities.emplace(entity.GetUUID(), entity);
		if (entities.empty())
		{
			outError = "the scene has no enabled NavMesh";
			return std::nullopt;
		}
		std::vector<BakedNavMesh> baked;
		for (const auto& [uuid, entity] : entities)
		{
			Ref<const NavMeshData> mesh = Bake(shapes, entity, outError);
			if (!mesh)
				return std::nullopt;
			baked.push_back({ uuid, std::move(mesh) });
		}
		return baked;
	}

	std::string DescribeNavMeshProblem(Entity entity, const NavMeshData* mesh, const StaticPhysicsShapes* shapes)
	{
		const auto& component = entity.GetComponent<NavMeshComponent>();
		const glm::mat4 world = entity.GetScene()->GetWorldTransform(entity);
		const auto frame = GetVolumeFrame(world);
		if (!frame)
			return "has a transform that cannot place a box";
		if (!mesh)
			return "is not baked: agents find no way in it (navigation.bake)";
		if (const glm::vec3 size = GetBoxSize(component, world); glm::any(glm::greaterThan(glm::abs(size - mesh->Size), glm::vec3(0.01f) + size * 1e-4f)))
			return "was baked with a box of another size; bake it again";
		if (GetSettings(component) != mesh->Agent)
			return "was baked for other agents or cells; bake it again";
		if (shapes && CollectGeometry(*shapes, component, *frame, mesh->Size, false).GetHash() != mesh->SourceHash)
			return "is out of date: static colliders in its box changed since it was baked";
		return {};
	}

}
