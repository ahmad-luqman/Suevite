#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	// Where agents can stand in a NavMesh's box (.bnavmesh, written by navigation.bake): convex polygons in square tiles, and
	// triangles that follow the ground more closely than they do. Immutable once published; AssetManager loads and caches it.
	// Everything is in the entity's own space, unscaled, with the box around its origin. NavMeshSurface makes Detour's mesh of
	// it: files hold no Detour data, which nothing could check.
	struct NavMeshData
	{
		static constexpr std::string_view Extension = ".bnavmesh";
		// Side of a tile in cells.
		static constexpr uint32_t TileCells = 128;
		// Detour numbers polygons with 22 bits, tile and polygon together.
		static constexpr uint32_t TileBits = 10;
		static constexpr uint32_t PolygonBits = 12;
		static constexpr uint32_t MaxTiles = 1u << TileBits;
		static constexpr uint32_t MaxTilePolygons = 1u << PolygonBits;
		// Recast counts a column's cells with 13 bits.
		static constexpr uint32_t MaxCellsUp = 8191;
		static constexpr uint32_t PolygonVertices = 6;
		// In Polygon::Vertices past the last one, and in Neighbors for an edge with nothing behind it.
		static constexpr uint16_t None = 0xffff;
		// Plus 0 to 3 in Neighbors: the edge lies on the tile's -X, +Z, +X or -Z side, and the next tile may continue behind it.
		static constexpr uint16_t TileEdge = 0x8000;

		// What the ground was measured for: the NavMesh's fields of these names.
		struct AgentSettings
		{
			float AgentRadius = 0.0f;
			float AgentHeight = 0.0f;
			float MaxSlope = 0.0f;
			float StepHeight = 0.0f;
			float CellSize = 0.0f;

			bool operator==(const AgentSettings&) const = default;
		};

		struct Polygon
		{
			std::array<uint16_t, PolygonVertices> Vertices;
			// Behind the edge from the vertex of the same index to the next: a polygon of the tile, None, or a TileEdge.
			std::array<uint16_t, PolygonVertices> Neighbors;
			// How many of the tile's DetailVertices and DetailTriangles are this polygon's; they follow those of the one before.
			uint8_t DetailVertices = 0;
			uint8_t DetailTriangles = 0;

			uint32_t GetVertexCount() const;
		};

		struct Tile
		{
			uint32_t X = 0;
			uint32_t Z = 0;
			// In cells from the tile's lowest corner (GetTileMin).
			std::vector<glm::u16vec3> Vertices;
			std::vector<Polygon> Polygons;
			std::vector<glm::vec3> DetailVertices;
			// Three corners, counting the polygon's vertices and then its detail vertices, and Detour's flags of the edges.
			std::vector<std::array<uint8_t, 4>> DetailTriangles;
		};

		AgentSettings Agent;
		// The box in meters.
		glm::vec3 Size = glm::vec3(1.0f);
		// Of the colliders it was made from (StaticGeometry::GetHash).
		uint64_t SourceHash = 0;
		std::vector<Tile> Tiles;

		float GetCellHeight() const { return Agent.CellSize * 0.5f; }
		float GetTileSize() const { return Agent.CellSize * static_cast<float>(TileCells); }
		// Along X and Z.
		glm::uvec2 GetTileCounts() const { return GetTileCounts(Size, Agent.CellSize); }
		static glm::uvec2 GetTileCounts(const glm::vec3& size, float cellSize);
		glm::vec3 GetTileMin(const Tile& tile) const;
		glm::vec3 GetVertex(const Tile& tile, uint16_t vertex) const;
		uint32_t GetPolygonCount() const;
		// Of the polygons, seen from above, in square meters.
		float GetArea() const;

		static bool IsNavMeshFile(const std::string& path);
		// Whether a mesh for these agents can cover the box: the problem, or empty.
		static std::string ValidateGrid(const glm::vec3& size, const AgentSettings& agent);
		// Strict: exact length, known version, and every index and number in its range, so that Detour can take the result.
		static std::optional<NavMeshData> Parse(std::span<const uint8_t> data, std::string& outError);
		// What Parse would refuse about the tiles: the problem, or empty.
		std::string ValidateTiles() const;
		// The same for one tile by itself, which need not be in Tiles.
		std::string ValidateTile(const Tile& tile) const;
		std::vector<uint8_t> Serialize() const;
	};

}
