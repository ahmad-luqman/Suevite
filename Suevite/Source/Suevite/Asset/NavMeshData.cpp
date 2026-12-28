#include "Suevite/Asset/NavMeshData.h"

#include "Suevite/Core/FileSystem.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace Suevite {

	namespace {

		// Little-endian: the magic, the version, Agent, Size, SourceHash and the number of tiles, then each tile: X, Z and the
		// lengths of its four arrays, and the arrays.
		constexpr std::string_view Magic = "SVNAVMSH";
		constexpr uint32_t Version = 1;
		constexpr size_t TileHeaderSize = size_t{ 6 } * 4;
		constexpr size_t VertexSize = size_t{ 3 } * 2;
		constexpr size_t PolygonSize = size_t{ NavMeshData::PolygonVertices } * 2 * 2 + 2;
		constexpr size_t DetailVertexSize = size_t{ 3 } * 4;
		constexpr size_t DetailTriangleSize = 4;

		// Reads past the end give zeros and set Failed.
		class Reader
		{
		public:
			explicit Reader(std::span<const uint8_t> data)
				: m_Data(data)
			{
			}

			uint8_t U8()
			{
				if (m_Data.empty())
				{
					Failed = true;
					return 0;
				}
				const uint8_t value = m_Data.front();
				m_Data = m_Data.subspan(1);
				return value;
			}
			uint16_t U16()
			{
				const uint16_t low = U8();
				return static_cast<uint16_t>(low | U8() << 8);
			}
			uint32_t U32()
			{
				const uint32_t low = U16();
				return low | uint32_t{ U16() } << 16;
			}
			float F32() { return std::bit_cast<float>(U32()); }
			size_t GetRemaining() const { return m_Data.size(); }

			bool Failed = false;

		private:
			std::span<const uint8_t> m_Data;
		};

		void WriteU16(std::vector<uint8_t>& out, uint16_t value)
		{
			out.push_back(static_cast<uint8_t>(value & 0xff));
			out.push_back(static_cast<uint8_t>(value >> 8));
		}

		void WriteU32(std::vector<uint8_t>& out, uint32_t value)
		{
			WriteU16(out, static_cast<uint16_t>(value & 0xffff));
			WriteU16(out, static_cast<uint16_t>(value >> 16));
		}

		void WriteF32(std::vector<uint8_t>& out, float value)
		{
			WriteU32(out, std::bit_cast<uint32_t>(value));
		}

		// Whether a ray that leaves a polygon by an edge comes into the neighbor and goes on: Detour's rays trust that and would walk
		// in circles forever. The polygons are to be convex, wound alike, and to share edges both ways. Expects indices that exist.
		const char* ValidateShapes(const NavMeshData::Tile& tile)
		{
			for (size_t index = 0; index < tile.Polygons.size(); index++)
			{
				const NavMeshData::Polygon& polygon = tile.Polygons[index];
				const uint32_t count = polygon.GetVertexCount();
				const auto corner = [&](uint32_t i) { return glm::ivec3(tile.Vertices[polygon.Vertices[i % count]]); };
				bool flat = true;
				for (uint32_t i = 0; i < count; i++)
				{
					const glm::ivec3 from = corner(i), way = corner(i + 1) - from;
					if (way.x == 0 && way.z == 0)
						return "a polygon has an edge without a length";
					for (uint32_t other = 0; other < count; other++)
					{
						const glm::ivec3 offset = corner(other) - from;
						const int side = way.z * offset.x - way.x * offset.z;
						if (side < 0)
							return "a polygon is not convex";
						flat = flat && side == 0;
					}
					const uint16_t neighbor = polygon.Neighbors[i];
					if (neighbor == NavMeshData::None)
						continue;
					if (neighbor >= NavMeshData::TileEdge)
					{
						constexpr int End = static_cast<int>(NavMeshData::TileCells);
						const glm::ivec3 to = corner(i + 1);
						const bool on[] = { from.x == 0 && to.x == 0, from.z == End && to.z == End, from.x == End && to.x == End, from.z == 0 && to.z == 0 };
						if (!on[neighbor - NavMeshData::TileEdge])
							return "an edge is not on the tile's side it names";
						continue;
					}
					const NavMeshData::Polygon& beyond = tile.Polygons[neighbor];
					const uint32_t beyondCount = beyond.GetVertexCount();
					bool shared = false;
					for (uint32_t edge = 0; edge < beyondCount; edge++)
						shared = shared || (beyond.Neighbors[edge] == index && beyond.Vertices[edge] == polygon.Vertices[(i + 1) % count] && beyond.Vertices[(edge + 1) % beyondCount] == polygon.Vertices[i]);
					if (!shared)
						return "two neighbors do not share an edge";
				}
				if (flat)
					return "a polygon has no area";
			}
			return nullptr;
		}

		std::string FindTileProblem(const NavMeshData& mesh, const NavMeshData::Tile& tile)
		{
			const glm::uvec2 counts = mesh.GetTileCounts();
			if (tile.X >= counts.x || tile.Z >= counts.y)
				return "it lies outside the box";
			if (tile.Vertices.empty() || tile.Polygons.empty() || tile.Vertices.size() >= NavMeshData::None || tile.Polygons.size() > NavMeshData::MaxTilePolygons)
				return fmt::format("it has {} vertices and {} polygons, which take 1 to {} and 1 to {}", tile.Vertices.size(), tile.Polygons.size(), NavMeshData::None - 1, NavMeshData::MaxTilePolygons);
			if (tile.DetailVertices.size() > UINT16_MAX)
				return "it has too many detail vertices";
			for (const glm::u16vec3& vertex : tile.Vertices)
				if (vertex.x > NavMeshData::TileCells || vertex.z > NavMeshData::TileCells || vertex.y > NavMeshData::MaxCellsUp + 1)
					return "a vertex lies outside it";
			size_t detailVertices = 0, detailTriangles = 0;
			for (const NavMeshData::Polygon& polygon : tile.Polygons)
			{
				const uint32_t count = polygon.GetVertexCount();
				if (count < 3)
					return "a polygon has fewer than three vertices";
				for (uint32_t i = 0; i < NavMeshData::PolygonVertices; i++)
				{
					const uint16_t vertex = polygon.Vertices[i], neighbor = polygon.Neighbors[i];
					if (i >= count ? vertex != NavMeshData::None || neighbor != NavMeshData::None : vertex >= tile.Vertices.size())
						return "a polygon has a vertex that is not there";
					const bool tileEdge = neighbor >= NavMeshData::TileEdge && neighbor < NavMeshData::TileEdge + 4;
					if (neighbor != NavMeshData::None && !tileEdge && neighbor >= tile.Polygons.size())
						return "a polygon has a neighbor that is not there";
				}
				// Every polygon has triangles, which is where its heights come from.
				if (polygon.DetailTriangles == 0 || detailTriangles + polygon.DetailTriangles > tile.DetailTriangles.size())
					return "a polygon's triangles are missing";
				uint8_t rims = 0;
				for (size_t i = 0; i < polygon.DetailTriangles; i++)
				{
					for (size_t corner = 0; corner < 3; corner++)
						if (tile.DetailTriangles[detailTriangles + i][corner] >= count + polygon.DetailVertices)
							return "a triangle has a corner that is not there";
					rims |= tile.DetailTriangles[detailTriangles + i][3];
				}
				// Detour looks for the nearest edge on the polygon's rim, and trusts that there is one. Two bits per edge, the lower for that.
				if (rims == 0 || (rims & ~0x15) != 0)
					return "a polygon's triangles have wrong edges";
				detailVertices += polygon.DetailVertices;
				detailTriangles += polygon.DetailTriangles;
			}
			if (const char* problem = ValidateShapes(tile))
				return problem;
			if (detailVertices != tile.DetailVertices.size() || detailTriangles != tile.DetailTriangles.size())
				return "its triangles belong to no polygon";
			const glm::vec3 margin(mesh.Agent.CellSize * 2.0f);
			const glm::vec3 low = mesh.GetTileMin(tile) - margin;
			const glm::vec3 high = mesh.GetTileMin(tile) + glm::vec3(mesh.GetTileSize(), mesh.Size.y, mesh.GetTileSize()) + margin;
			for (const glm::vec3& vertex : tile.DetailVertices)
				// Written so that what is not a number fails too.
				if (!glm::all(glm::greaterThanEqual(vertex, low)) || !glm::all(glm::lessThanEqual(vertex, high)))
					return "a detail vertex lies outside it";
			return {};
		}

	}

	uint32_t NavMeshData::Polygon::GetVertexCount() const
	{
		return static_cast<uint32_t>(std::ranges::find(Vertices, None) - Vertices.begin());
	}

	glm::uvec2 NavMeshData::GetTileCounts(const glm::vec3& size, float cellSize)
	{
		const float tile = cellSize * static_cast<float>(TileCells);
		// A box a rounding error larger than its tiles needs no further row.
		return glm::uvec2(glm::max(glm::ceil(glm::vec2(size.x, size.z) / tile - 1e-4f), 1.0f));
	}

	glm::vec3 NavMeshData::GetTileMin(const Tile& tile) const
	{
		return glm::vec3(static_cast<float>(tile.X), 0.0f, static_cast<float>(tile.Z)) * GetTileSize() - Size * 0.5f;
	}

	glm::vec3 NavMeshData::GetVertex(const Tile& tile, uint16_t vertex) const
	{
		return GetTileMin(tile) + glm::vec3(tile.Vertices[vertex]) * glm::vec3(Agent.CellSize, GetCellHeight(), Agent.CellSize);
	}

	uint32_t NavMeshData::GetPolygonCount() const
	{
		size_t count = 0;
		for (const Tile& tile : Tiles)
			count += tile.Polygons.size();
		return static_cast<uint32_t>(count);
	}

	float NavMeshData::GetArea() const
	{
		// Exact in cells, so the order of tiles does not matter.
		int64_t twice = 0;
		for (const Tile& tile : Tiles)
			for (const Polygon& polygon : tile.Polygons)
			{
				const glm::ivec3 first(tile.Vertices[polygon.Vertices[0]]);
				int64_t sum = 0;
				for (uint32_t i = 2; i < polygon.GetVertexCount(); i++)
				{
					const glm::ivec3 a = glm::ivec3(tile.Vertices[polygon.Vertices[i - 1]]) - first, b = glm::ivec3(tile.Vertices[polygon.Vertices[i]]) - first;
					sum += int64_t{ a.x } * b.z - int64_t{ a.z } * b.x;
				}
				twice += std::abs(sum);
			}
		return static_cast<float>(twice) * 0.5f * Agent.CellSize * Agent.CellSize;
	}

	bool NavMeshData::IsNavMeshFile(const std::string& path)
	{
		return FileSystem::GetLowercaseExtension(FileSystem::PathFromUtf8(path)) == Extension;
	}

	std::string NavMeshData::ValidateGrid(const glm::vec3& size, const AgentSettings& agent)
	{
		constexpr float MaxSize = 100000.0f;
		if (!glm::all(glm::greaterThan(size, glm::vec3(0.0f))) || !glm::all(glm::lessThanEqual(size, glm::vec3(MaxSize))))
			return fmt::format("a size of {} x {} x {} m, which must be above 0 and at most {}", size.x, size.y, size.z, MaxSize);
		const auto within = [](float value, float low, float high) { return value >= low && value <= high; };
		if (!within(agent.CellSize, 0.001f, 1000.0f) || !within(agent.AgentRadius, 0.0f, 1000.0f) || !within(agent.AgentHeight, 0.001f, 1000.0f) || !within(agent.StepHeight, 0.0f, 1000.0f) || !within(agent.MaxSlope, 0.0f, 90.0f))
			return "agent settings out of range";
		// Beyond these a tile's margin outgrows it, and Recast its bytes.
		if (agent.AgentRadius / agent.CellSize > 60.0f)
			return fmt::format("cells of {} m, which are too small for agents with a radius of {} m (at least a sixtieth of it)", agent.CellSize, agent.AgentRadius);
		if (agent.AgentHeight / (agent.CellSize * 0.5f) > 250.0f)
			return fmt::format("cells of {} m, which are too small for agents {} m tall (at least a 125th of it)", agent.CellSize, agent.AgentHeight);
		if (const float up = size.y / (agent.CellSize * 0.5f); up > static_cast<float>(MaxCellsUp))
			return fmt::format("a height of {} m, which is too much for cells of {} m (at most {} m)", size.y, agent.CellSize, static_cast<float>(MaxCellsUp) * agent.CellSize * 0.5f);
		const glm::vec2 tiles = glm::ceil(glm::vec2(size.x, size.z) / (agent.CellSize * static_cast<float>(TileCells)) - 1e-4f);
		if (glm::max(tiles.x, 1.0f) * glm::max(tiles.y, 1.0f) > static_cast<float>(MaxTiles))
			return fmt::format("{} x {} m of ground, which is too much for cells of {} m: use larger ones, or several boxes", size.x, size.z, agent.CellSize);
		return {};
	}

	std::string NavMeshData::ValidateTile(const Tile& tile) const
	{
		return FindTileProblem(*this, tile);
	}

	std::string NavMeshData::ValidateTiles() const
	{
		if (Tiles.empty() || Tiles.size() > MaxTiles)
			return fmt::format("it has {} tiles, which take 1 to {}", Tiles.size(), MaxTiles);
		for (size_t i = 0; i < Tiles.size(); i++)
		{
			if (i > 0 && std::pair(Tiles[i].Z, Tiles[i].X) <= std::pair(Tiles[i - 1].Z, Tiles[i - 1].X))
				return "its tiles are not in order";
			if (const std::string problem = ValidateTile(Tiles[i]); !problem.empty())
				return fmt::format("tile {}: {}", i, problem);
		}
		return {};
	}

	std::optional<NavMeshData> NavMeshData::Parse(std::span<const uint8_t> data, std::string& outError)
	{
		const auto fail = [&](std::string reason) {
			outError = std::move(reason);
			return std::nullopt;
		};
		if (data.size() < Magic.size() || !std::ranges::equal(Magic, data.first(Magic.size()), [](char a, uint8_t b) { return static_cast<uint8_t>(a) == b; }))
			return fail("not a navigation mesh file");
		Reader read(data.subspan(Magic.size()));
		if (const uint32_t version = read.U32(); version != Version)
			return fail(fmt::format("version {} is not supported (this engine reads version {}); bake it again", version, Version));
		NavMeshData mesh;
		for (float* value : { &mesh.Agent.AgentRadius, &mesh.Agent.AgentHeight, &mesh.Agent.MaxSlope, &mesh.Agent.StepHeight, &mesh.Agent.CellSize, &mesh.Size.x, &mesh.Size.y, &mesh.Size.z })
			*value = read.F32();
		mesh.SourceHash = read.U32();
		mesh.SourceHash |= uint64_t{ read.U32() } << 32;
		const uint32_t tiles = read.U32();
		if (read.Failed)
			return fail("it ends early");
		if (const std::string problem = ValidateGrid(mesh.Size, mesh.Agent); !problem.empty())
			return fail("it has " + problem);
		if (tiles > MaxTiles)
			return fail(fmt::format("it has {} tiles, which take 1 to {}", tiles, MaxTiles));
		for (uint32_t i = 0; i < tiles; i++)
		{
			Tile& tile = mesh.Tiles.emplace_back();
			tile.X = read.U32();
			tile.Z = read.U32();
			const uint64_t vertices = read.U32(), polygons = read.U32(), detailVertices = read.U32(), detailTriangles = read.U32();
			// Before allocating: a file cannot claim more than it holds.
			if (read.Failed || vertices * VertexSize + polygons * PolygonSize + detailVertices * DetailVertexSize + detailTriangles * DetailTriangleSize > read.GetRemaining())
				return fail("it ends early");
			tile.Vertices.resize(vertices);
			for (glm::u16vec3& vertex : tile.Vertices)
				for (glm::length_t axis = 0; axis < 3; axis++)
					vertex[axis] = read.U16();
			tile.Polygons.resize(polygons);
			for (Polygon& polygon : tile.Polygons)
			{
				for (uint16_t& vertex : polygon.Vertices)
					vertex = read.U16();
				for (uint16_t& neighbor : polygon.Neighbors)
					neighbor = read.U16();
				polygon.DetailVertices = read.U8();
				polygon.DetailTriangles = read.U8();
			}
			tile.DetailVertices.resize(detailVertices);
			for (glm::vec3& vertex : tile.DetailVertices)
				for (glm::length_t axis = 0; axis < 3; axis++)
					vertex[axis] = read.F32();
			tile.DetailTriangles.resize(detailTriangles);
			for (std::array<uint8_t, 4>& triangle : tile.DetailTriangles)
				for (uint8_t& value : triangle)
					value = read.U8();
		}
		if (read.GetRemaining() != 0)
			return fail(fmt::format("it has {} bytes too many", read.GetRemaining()));
		if (const std::string problem = mesh.ValidateTiles(); !problem.empty())
			return fail(problem);
		return mesh;
	}

	std::vector<uint8_t> NavMeshData::Serialize() const
	{
		std::vector<uint8_t> data(Magic.begin(), Magic.end());
		WriteU32(data, Version);
		for (const float value : { Agent.AgentRadius, Agent.AgentHeight, Agent.MaxSlope, Agent.StepHeight, Agent.CellSize, Size.x, Size.y, Size.z })
			WriteF32(data, value);
		WriteU32(data, static_cast<uint32_t>(SourceHash & 0xffffffff));
		WriteU32(data, static_cast<uint32_t>(SourceHash >> 32));
		WriteU32(data, static_cast<uint32_t>(Tiles.size()));
		for (const Tile& tile : Tiles)
		{
			data.reserve(data.size() + TileHeaderSize + tile.Vertices.size() * VertexSize + tile.Polygons.size() * PolygonSize + tile.DetailVertices.size() * DetailVertexSize + tile.DetailTriangles.size() * DetailTriangleSize);
			for (const size_t value : { size_t{ tile.X }, size_t{ tile.Z }, tile.Vertices.size(), tile.Polygons.size(), tile.DetailVertices.size(), tile.DetailTriangles.size() })
				WriteU32(data, static_cast<uint32_t>(value));
			for (const glm::u16vec3& vertex : tile.Vertices)
				for (glm::length_t axis = 0; axis < 3; axis++)
					WriteU16(data, vertex[axis]);
			for (const Polygon& polygon : tile.Polygons)
			{
				for (const uint16_t vertex : polygon.Vertices)
					WriteU16(data, vertex);
				for (const uint16_t neighbor : polygon.Neighbors)
					WriteU16(data, neighbor);
				data.push_back(polygon.DetailVertices);
				data.push_back(polygon.DetailTriangles);
			}
			for (const glm::vec3& vertex : tile.DetailVertices)
				for (glm::length_t axis = 0; axis < 3; axis++)
					WriteF32(data, vertex[axis]);
			for (const std::array<uint8_t, 4>& triangle : tile.DetailTriangles)
				data.insert(data.end(), triangle.begin(), triangle.end());
		}
		return data;
	}

}
