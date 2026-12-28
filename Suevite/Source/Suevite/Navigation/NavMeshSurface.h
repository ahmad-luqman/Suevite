#pragma once

#include "Suevite/Asset/NavMeshData.h"
#include "Suevite/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <vector>

class dtNavMesh;
class dtNavMeshQuery;

namespace Suevite {

	class Random;

	// Detour's mesh of a NavMeshData and the questions asked of it, all in the mesh's own space. Its searches share memory, so
	// one thread uses it at a time.
	class NavMeshSurface
	{
	public:
		// A place on the mesh.
		struct Point
		{
			// Detour's reference of the polygon, never 0.
			uint32_t Polygon = 0;
			glm::vec3 Position = glm::vec3(0.0f);
		};

		struct Path
		{
			// The start, the corners around walls, and the end, on the mesh.
			std::vector<glm::vec3> Points;
			// Whether it ends at the end asked for, or as near to it as there is a way.
			bool Complete = false;
		};

		struct RayHit
		{
			// Whether a wall or an edge stopped it, and where it got to.
			bool Hit = false;
			glm::vec3 Position = glm::vec3(0.0f);
			// Of the wall, level.
			glm::vec3 Normal = glm::vec3(0.0f);
		};

		// Null, logging why, when Detour refuses the mesh.
		static Ref<NavMeshSurface> Create(Ref<const NavMeshData> data);
		~NavMeshSurface();
		NavMeshSurface(const NavMeshSurface&) = delete;
		NavMeshSurface& operator=(const NavMeshSurface&) = delete;

		const Ref<const NavMeshData>& GetData() const { return m_Data; }
		// For crowds, which only read it.
		dtNavMesh* GetDetourMesh() const;
		dtNavMeshQuery* GetDetourQuery() const;

		// The place nearest to `position`, at most `maxDistance` away.
		std::optional<Point> FindNearest(const glm::vec3& position, float maxDistance) const;
		std::optional<Path> FindPath(const Point& from, const Point& to) const;
		// Along the ground in a straight line, whatever its height.
		std::optional<RayHit> Raycast(const Point& from, const glm::vec3& to) const;
		// Every square meter is as likely as the next.
		Point GetRandomPoint(Random& random) const;
		// Within `radius` of the center and with a way there; the center when no other was found.
		Point GetRandomPoint(const Point& center, float radius, Random& random) const;
		// The corners of a way through these polygons.
		std::vector<glm::vec3> FindCorners(const glm::vec3& from, const glm::vec3& to, const uint32_t* polygons, int count) const;

	private:
		struct Impl;
		explicit NavMeshSurface(Ref<const NavMeshData> data);

		Ref<const NavMeshData> m_Data;
		Scope<Impl> m_Impl;
	};

}
