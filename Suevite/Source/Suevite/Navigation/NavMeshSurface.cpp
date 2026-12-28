#include "Suevite/Navigation/NavMeshSurface.h"

#include "Suevite/Core/Log.h"
#include "Suevite/Core/Profiler.h"
#include "Suevite/Math/Random.h"

#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <memory>
#include <span>
#include <utility>

namespace Suevite {

	static_assert(NavMeshData::PolygonVertices == DT_VERTS_PER_POLYGON);
	static_assert(sizeof(dtPolyRef) == sizeof(uint32_t));

	namespace {

		// How many polygons one search looks at, and the longest path it returns.
		constexpr int MaxSearchNodes = 16384;
		constexpr int MaxPathPolygons = 4096;

		struct DetourFree
		{
			void operator()(dtNavMesh* mesh) const { dtFreeNavMesh(mesh); }
			void operator()(dtNavMeshQuery* query) const { dtFreeNavMeshQuery(query); }
		};

		bool AddTile(dtNavMesh& navMesh, const NavMeshData& data, const NavMeshData::Tile& tile)
		{
			const size_t polygonCount = tile.Polygons.size();
			std::vector<uint16_t> vertices, polygons, flags(polygonCount, 1);
			for (const glm::u16vec3& vertex : tile.Vertices)
				vertices.insert(vertices.end(), { vertex.x, vertex.y, vertex.z });
			std::vector<uint8_t> areas(polygonCount, 0);
			// A polygon's detail vertices begin with its own.
			std::vector<uint32_t> detailMeshes;
			std::vector<glm::vec3> detailVertices;
			size_t extra = 0;
			uint32_t triangle = 0;
			for (const NavMeshData::Polygon& polygon : tile.Polygons)
			{
				polygons.insert(polygons.end(), polygon.Vertices.begin(), polygon.Vertices.end());
				polygons.insert(polygons.end(), polygon.Neighbors.begin(), polygon.Neighbors.end());
				const uint32_t count = polygon.GetVertexCount();
				detailMeshes.insert(detailMeshes.end(), { static_cast<uint32_t>(detailVertices.size()), count + polygon.DetailVertices, triangle, polygon.DetailTriangles });
				for (uint32_t i = 0; i < count; i++)
					detailVertices.push_back(data.GetVertex(tile, polygon.Vertices[i]));
				for (uint32_t i = 0; i < polygon.DetailVertices; i++)
					detailVertices.push_back(tile.DetailVertices[extra++]);
				triangle += polygon.DetailTriangles;
			}

			dtNavMeshCreateParams params{};
			params.verts = vertices.data();
			params.vertCount = static_cast<int>(tile.Vertices.size());
			params.polys = polygons.data();
			params.polyFlags = flags.data();
			params.polyAreas = areas.data();
			params.polyCount = static_cast<int>(polygonCount);
			params.nvp = static_cast<int>(NavMeshData::PolygonVertices);
			params.detailMeshes = detailMeshes.data();
			params.detailVerts = &detailVertices.front().x;
			params.detailVertsCount = static_cast<int>(detailVertices.size());
			params.detailTris = tile.DetailTriangles.front().data();
			params.detailTriCount = static_cast<int>(tile.DetailTriangles.size());
			params.tileX = static_cast<int>(tile.X);
			params.tileY = static_cast<int>(tile.Z);
			const glm::vec3 low = data.GetTileMin(tile);
			const glm::vec3 high = low + glm::vec3(data.GetTileSize(), data.Size.y + data.Agent.CellSize, data.GetTileSize());
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				params.bmin[axis] = low[axis];
				params.bmax[axis] = high[axis];
			}
			params.walkableHeight = data.Agent.AgentHeight;
			params.walkableRadius = data.Agent.AgentRadius;
			params.walkableClimb = data.Agent.StepHeight;
			params.cs = data.Agent.CellSize;
			params.ch = data.GetCellHeight();
			params.buildBvTree = true;

			unsigned char* bytes = nullptr;
			int size = 0;
			if (!dtCreateNavMeshData(&params, &bytes, &size))
				return false;
			if (dtStatusSucceed(navMesh.addTile(bytes, size, DT_TILE_FREE_DATA, 0, nullptr)))
				return true;
			dtFree(bytes);
			return false;
		}

		glm::vec3 GetPointInTriangle(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, Random& random)
		{
			float u = random.Float(), v = random.Float();
			if (u + v > 1.0f)
			{
				u = 1.0f - u;
				v = 1.0f - v;
			}
			return a + (b - a) * u + (c - a) * v;
		}

		float GetLevelArea(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
		{
			return std::abs((b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x)) * 0.5f;
		}

	}

	struct NavMeshSurface::Impl
	{
		std::unique_ptr<dtNavMesh, DetourFree> Mesh;
		std::unique_ptr<dtNavMeshQuery, DetourFree> Query;
		dtQueryFilter Filter;
		// The area up to and with each polygon, in the order of the data's.
		std::vector<float> Areas;
		// Scratch space of searches.
		std::vector<dtPolyRef> Polygons;

		// A polygon's corners.
		std::vector<glm::vec3> GetPolygon(dtPolyRef reference) const
		{
			const dtMeshTile* tile = nullptr;
			const dtPoly* polygon = nullptr;
			std::vector<glm::vec3> corners;
			if (dtStatusFailed(Mesh->getTileAndPolyByRef(reference, &tile, &polygon)))
				return corners;
			for (unsigned char i = 0; i < polygon->vertCount; i++)
			{
				const float* vertex = &tile->verts[size_t{ polygon->verts[i] } * 3];
				corners.emplace_back(vertex[0], vertex[1], vertex[2]);
			}
			return corners;
		}

		Point GetRandomPoint(dtPolyRef reference, Random& random) const
		{
			const std::vector<glm::vec3> corners = GetPolygon(reference);
			float area = 0.0f;
			for (size_t i = 2; i < corners.size(); i++)
				area += GetLevelArea(corners[0], corners[i - 1], corners[i]);
			float rest = random.Float() * area;
			size_t corner = 2;
			for (; corner + 1 < corners.size(); corner++)
			{
				const float part = GetLevelArea(corners[0], corners[corner - 1], corners[corner]);
				if (rest < part)
					break;
				rest -= part;
			}
			Point point{ reference, GetPointInTriangle(corners[0], corners[corner - 1], corners[corner], random) };
			SetHeight(point);
			return point;
		}

		// From the triangles, which follow the ground.
		void SetHeight(Point& point) const
		{
			if (float height = 0.0f; dtStatusSucceed(Query->getPolyHeight(point.Polygon, &point.Position.x, &height)))
				point.Position.y = height;
		}
	};

	NavMeshSurface::NavMeshSurface(Ref<const NavMeshData> data)
		: m_Data(std::move(data))
		, m_Impl(CreateScope<Impl>())
	{
	}

	NavMeshSurface::~NavMeshSurface() = default;

	Ref<NavMeshSurface> NavMeshSurface::Create(Ref<const NavMeshData> data)
	{
		SV_PROFILE_SCOPE("Navigation mesh");
		const auto fail = [](const char* reason) {
			SV_CORE_ERROR("Navigation mesh: {}", reason);
			return nullptr;
		};
		Ref<NavMeshSurface> surface(new NavMeshSurface(std::move(data)));
		Impl& impl = *surface->m_Impl;
		const NavMeshData& source = *surface->m_Data;
		impl.Mesh.reset(dtAllocNavMesh());
		impl.Query.reset(dtAllocNavMeshQuery());
		dtNavMeshParams params{};
		const glm::vec3 origin = source.Size * -0.5f;
		for (glm::length_t axis = 0; axis < 3; axis++)
			params.orig[axis] = origin[axis];
		params.tileWidth = params.tileHeight = source.GetTileSize();
		params.maxTiles = static_cast<int>(NavMeshData::MaxTiles);
		params.maxPolys = static_cast<int>(NavMeshData::MaxTilePolygons);
		if (!impl.Mesh || !impl.Query || dtStatusFailed(impl.Mesh->init(&params)))
			return fail("out of memory");
		float area = 0.0f;
		for (const NavMeshData::Tile& tile : source.Tiles)
		{
			if (!AddTile(*impl.Mesh, source, tile))
				return fail("a tile was refused");
			for (const NavMeshData::Polygon& polygon : tile.Polygons)
			{
				const glm::vec3 first = source.GetVertex(tile, polygon.Vertices[0]);
				for (uint32_t i = 2; i < polygon.GetVertexCount(); i++)
					area += GetLevelArea(first, source.GetVertex(tile, polygon.Vertices[i - 1]), source.GetVertex(tile, polygon.Vertices[i]));
				impl.Areas.push_back(area);
			}
		}
		if (dtStatusFailed(impl.Query->init(impl.Mesh.get(), std::clamp(static_cast<int>(impl.Areas.size()) * 2, 256, MaxSearchNodes))))
			return fail("out of memory");
		impl.Polygons.resize(static_cast<size_t>(MaxPathPolygons));
		return surface;
	}

	dtNavMesh* NavMeshSurface::GetDetourMesh() const
	{
		return m_Impl->Mesh.get();
	}

	dtNavMeshQuery* NavMeshSurface::GetDetourQuery() const
	{
		return m_Impl->Query.get();
	}

	std::optional<NavMeshSurface::Point> NavMeshSurface::FindNearest(const glm::vec3& position, float maxDistance) const
	{
		// Detour turns places into integers, so nothing far away may reach it.
		const glm::vec3 reach = m_Data->Size * 0.5f + glm::vec3(maxDistance + m_Data->GetTileSize());
		if (!glm::all(glm::lessThanEqual(glm::abs(position), reach)))
			return std::nullopt;
		const glm::vec3 extents(std::min(maxDistance, glm::max(m_Data->Size.x, glm::max(m_Data->Size.y, m_Data->Size.z)) + m_Data->GetTileSize()));
		Point point;
		dtPolyRef reference = 0;
		if (dtStatusFailed(m_Impl->Query->findNearestPoly(&position.x, &extents.x, &m_Impl->Filter, &reference, &point.Position.x)) || !reference || !(glm::distance(point.Position, position) <= maxDistance))
			return std::nullopt;
		point.Polygon = reference;
		return point;
	}

	std::vector<glm::vec3> NavMeshSurface::FindCorners(const glm::vec3& from, const glm::vec3& to, const uint32_t* polygons, int count) const
	{
		std::vector<glm::vec3> corners(static_cast<size_t>(count) + 2);
		int found = 0;
		if (dtStatusFailed(m_Impl->Query->findStraightPath(&from.x, &to.x, polygons, count, &corners.front().x, nullptr, nullptr, &found, static_cast<int>(corners.size()))))
			found = 0;
		corners.resize(static_cast<size_t>(found));
		return corners;
	}

	std::optional<NavMeshSurface::Path> NavMeshSurface::FindPath(const Point& from, const Point& to) const
	{
		int count = 0;
		const dtStatus status = m_Impl->Query->findPath(from.Polygon, to.Polygon, &from.Position.x, &to.Position.x, &m_Impl->Filter, m_Impl->Polygons.data(), &count, MaxPathPolygons);
		if (dtStatusFailed(status) || count == 0)
			return std::nullopt;
		Path path;
		Point end = to;
		const dtPolyRef last = m_Impl->Polygons[static_cast<size_t>(count) - 1];
		path.Complete = last == to.Polygon;
		if (!path.Complete && dtStatusFailed(m_Impl->Query->closestPointOnPoly(last, &to.Position.x, &end.Position.x, nullptr)))
			return std::nullopt;
		path.Points = FindCorners(from.Position, end.Position, m_Impl->Polygons.data(), count);
		if (path.Points.empty())
			return std::nullopt;
		// Already there: a path has two ends.
		if (path.Points.size() == 1)
			path.Points.push_back(end.Position);
		return path;
	}

	std::optional<NavMeshSurface::RayHit> NavMeshSurface::Raycast(const Point& from, const glm::vec3& to) const
	{
		float t = 0.0f;
		RayHit hit;
		int count = 0;
		const dtStatus status = m_Impl->Query->raycast(from.Polygon, &from.Position.x, &to.x, &m_Impl->Filter, &t, &hit.Normal.x, m_Impl->Polygons.data(), &count, MaxPathPolygons);
		if (dtStatusFailed(status) || count == 0)
			return std::nullopt;
		hit.Hit = t < 1.0f;
		if (!hit.Hit)
			hit.Normal = glm::vec3(0.0f);
		// Just short of the wall, where there is still ground.
		Point end{ m_Impl->Polygons[static_cast<size_t>(count) - 1], glm::mix(from.Position, to, hit.Hit ? t : 1.0f) };
		m_Impl->SetHeight(end);
		hit.Position = end.Position;
		return hit;
	}

	NavMeshSurface::Point NavMeshSurface::GetRandomPoint(Random& random) const
	{
		const float place = random.Float() * m_Impl->Areas.back();
		const auto polygon = static_cast<size_t>(std::min(std::ranges::upper_bound(m_Impl->Areas, place) - m_Impl->Areas.begin(), std::ssize(m_Impl->Areas) - 1));
		size_t rest = polygon;
		for (const NavMeshData::Tile& tile : m_Data->Tiles)
		{
			if (rest < tile.Polygons.size())
			{
				const dtMeshTile* added = std::as_const(*m_Impl->Mesh).getTileAt(static_cast<int>(tile.X), static_cast<int>(tile.Z), 0);
				return m_Impl->GetRandomPoint(m_Impl->Mesh->getPolyRefBase(added) | static_cast<dtPolyRef>(rest), random);
			}
			rest -= tile.Polygons.size();
		}
		return {};
	}

	NavMeshSurface::Point NavMeshSurface::GetRandomPoint(const Point& center, float radius, Random& random) const
	{
		int count = 0;
		const dtStatus status = m_Impl->Query->findPolysAroundCircle(center.Polygon, &center.Position.x, radius, &m_Impl->Filter, m_Impl->Polygons.data(), nullptr, nullptr, &count, MaxPathPolygons);
		if (dtStatusFailed(status) || count == 0)
			return center;
		// What was reached first is nearest.
		const std::span<const dtPolyRef> polygons(m_Impl->Polygons.data(), static_cast<size_t>(count));
		std::vector<float> areas;
		float area = 0.0f;
		for (const dtPolyRef reference : polygons)
		{
			const std::vector<glm::vec3> corners = m_Impl->GetPolygon(reference);
			// Large polygons mostly lie outside: only what of them the circle's square holds counts.
			glm::vec2 low(FLT_MAX), high(-FLT_MAX);
			for (const glm::vec3& corner : corners)
			{
				low = glm::min(low, glm::vec2(corner.x, corner.z));
				high = glm::max(high, glm::vec2(corner.x, corner.z));
			}
			const glm::vec2 middle(center.Position.x, center.Position.z);
			const glm::vec2 overlap = glm::max(glm::min(high, middle + radius) - glm::max(low, middle - radius), glm::vec2(0.0f));
			area += overlap.x * overlap.y;
			areas.push_back(area);
		}
		// A point of the circle that lies on a polygon with a way to it: every place is as likely.
		constexpr int Attempts = 64;
		for (int attempt = 0; attempt < Attempts; attempt++)
		{
			const glm::vec2 offset = glm::vec2(random.Float(), random.Float()) * 2.0f - 1.0f;
			if (glm::dot(offset, offset) > 1.0f)
				continue;
			const glm::vec3 position = center.Position + glm::vec3(offset.x, 0.0f, offset.y) * radius;
			for (const dtPolyRef reference : polygons)
			{
				glm::vec3 closest;
				bool over = false;
				if (dtStatusSucceed(m_Impl->Query->closestPointOnPoly(reference, &position.x, &closest.x, &over)) && over)
					return { reference, closest };
			}
		}
		// Little ground in a large circle.
		for (int attempt = 0; attempt < Attempts; attempt++)
		{
			const auto polygon = static_cast<size_t>(std::min(std::ranges::upper_bound(areas, random.Float() * area) - areas.begin(), std::ssize(areas) - 1));
			const Point point = m_Impl->GetRandomPoint(polygons[polygon], random);
			if (glm::distance(glm::vec2(point.Position.x, point.Position.z), glm::vec2(center.Position.x, center.Position.z)) <= radius)
				return point;
		}
		return center;
	}

}
