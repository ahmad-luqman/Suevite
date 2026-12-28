#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Core/UUID.h"
#include "Suevite/Navigation/NavMeshSurface.h"

#include <glm/glm.hpp>

#include <map>
#include <optional>
#include <vector>

namespace Suevite {

	class Random;
	class Scene;

	// The navigation meshes of a scene, and questions about ways over them in world space. Running or not: tools make one of
	// their own. A way never leads from one mesh to another. Main thread only.
	class NavMeshSet
	{
	public:
		// How far from the ground a place asked about may be.
		static constexpr float DefaultReach = 5.0f;

		struct Mesh
		{
			UUID Entity = 0;
			// From the mesh's space to the world, and back.
			glm::mat4 ToWorld = glm::mat4(1.0f);
			glm::mat4 ToMesh = glm::mat4(1.0f);
			Ref<NavMeshSurface> Surface;

			glm::vec3 GetWorld(const glm::vec3& point) const { return glm::vec3(ToWorld * glm::vec4(point, 1.0f)); }
			glm::vec3 GetLocal(const glm::vec3& point) const { return glm::vec3(ToMesh * glm::vec4(point, 1.0f)); }
			glm::vec3 GetUp() const { return glm::vec3(ToWorld[1]); }
		};

		struct Place
		{
			const Mesh* On = nullptr;
			NavMeshSurface::Point Point;
			glm::vec3 Position = glm::vec3(0.0f);
		};

		struct Path
		{
			std::vector<glm::vec3> Points;
			bool Complete = false;
			float Length = 0.0f;
		};

		// Takes the enabled NavMeshes as they are now: their places, and the meshes they name that loaded. Cheap when nothing
		// changed.
		void Refresh(Scene& scene);
		// Uses this mesh for the entity instead of the one its component names, from the next Refresh.
		void SetMesh(UUID entity, Ref<const NavMeshData> mesh);
		// Goes back to the one its component names.
		void ClearMesh(UUID entity);
		// By UUID.
		const std::vector<Mesh>& GetMeshes() const { return m_Meshes; }

		// The ground nearest to a place. Of meshes about as near, the one for the smallest agents of at least `agentRadius`; one
		// for smaller agents only when there is no other.
		std::optional<Place> FindNearest(const glm::vec3& position, float maxDistance = DefaultReach, float agentRadius = 0.0f) const;
		// Nullopt when either end is off the mesh that the start is on.
		std::optional<Path> FindPath(const glm::vec3& from, const glm::vec3& to, float maxDistance = DefaultReach, float agentRadius = 0.0f) const;
		// Nullopt when the start is off the meshes.
		std::optional<NavMeshSurface::RayHit> Raycast(const glm::vec3& from, const glm::vec3& to, float maxDistance = DefaultReach, float agentRadius = 0.0f) const;
		// Nullopt when there is no mesh.
		std::optional<glm::vec3> GetRandomPoint(Random& random) const;
		// Nullopt when the center is off the meshes.
		std::optional<glm::vec3> GetRandomPoint(const glm::vec3& center, float radius, Random& random, float agentRadius = 0.0f) const;

	private:
		std::vector<Mesh> m_Meshes;
		std::map<UUID, Ref<const NavMeshData>> m_Overrides;
	};

	float GetPathLength(const std::vector<glm::vec3>& points);
	// Lines along the mesh's outline and, fainter, between its polygons, in the editor's and Navigation.Draw's colors.
	void DrawNavMesh(const NavMeshData& mesh, const glm::mat4& toWorld);
	// Along the ground between the corners.
	void DrawNavPath(const NavMeshSet& meshes, const std::vector<glm::vec3>& points);

}
