#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Math/AABB.h"
#include "Suevite/Physics/PhysicsLayers.h"
#include "Suevite/Physics/PhysicsWorld.h"

#include <glm/glm.hpp>

#include <functional>
#include <unordered_set>
#include <vector>

namespace Suevite {

	class Entity;
	class Scene;

	// The surfaces of static bodies in a box, copied out of physics for baking navigation meshes. Reading it is thread-safe. Like
	// PhysicsShapeSnapshot, it must not outlive the last PhysicsWorld or StaticPhysicsShapes.
	class StaticGeometry
	{
	public:
		StaticGeometry();
		~StaticGeometry();
		StaticGeometry(StaticGeometry&&) noexcept;
		StaticGeometry& operator=(StaticGeometry&&) noexcept;
		StaticGeometry(const StaticGeometry&) = delete;
		StaticGeometry& operator=(const StaticGeometry&) = delete;

		// Three corners each, counter-clockwise from outside, in the space of the frame they were collected for.
		const std::vector<glm::vec3>& GetTriangles() const;
		// The convex shapes (boxes, spheres, capsules, hulls), whose inside is solid. A triangle mesh has none.
		size_t GetSolidCount() const;
		const AABB& GetSolidBounds(size_t solid) const;
		bool SolidContains(size_t solid, const glm::vec3& point) const;
		// Changes with the bodies' colliders and places, to about a centimeter, so that machines that round differently agree.
		uint64_t GetHash() const;

	private:
		friend class StaticPhysicsShapes;
		struct Impl;
		Scope<Impl> m_Impl;
	};

	// Which bodies StaticPhysicsShapes reads.
	enum class StaticPhysicsBodies
	{
		// The static ones alone: what never moves.
		Static,
		// And the kinematic ones that nothing in the scene says will move (StaysInPlace): where they are is where a game finds
		// them, unless a script moves them from elsewhere.
		StaticAndStill,
	};

	// Whether an edit scene shows a body where it will stay: nothing on the entity or above it moves it by itself (a script,
	// a navigation agent, a character, a bone attachment, root motion, a dynamic body), and no timeline animates it or
	// what is above it. `animated` holds the entities that timelines animate (PropertyAnimation::CollectTargets).
	bool StaysInPlace(Entity entity, const std::unordered_set<UUID>& animated);

	// The static physics bodies of a scene that has no PhysicsWorld, as sphere queries and rays see them: edit-mode previews
	// get what a playing chain or foot would meet without creating a world, which would write runtime records into the edit registry
	// and react to its components. It only reads the scene (a collider's mesh may load through AssetManager). Shapes are built
	// from the same components as in Play (PhysicsInternal::BuildColliderShape) and kept until those components, the entity's
	// scale or layer or a mesh asset change, so a moved body rebuilds nothing. Triggers, dynamic bodies, character controllers and,
	// unless asked for, kinematic bodies are left out: only static bodies are sure to stay where the edit scene shows them
	// once the game runs. Filters' triggers flag is therefore moot. Main thread only.
	class StaticPhysicsShapes
	{
	public:
		// Reads the scene at once, as Refresh does.
		explicit StaticPhysicsShapes(Scene& scene, StaticPhysicsBodies bodies = StaticPhysicsBodies::Static);
		~StaticPhysicsShapes();
		StaticPhysicsShapes(const StaticPhysicsShapes&) = delete;
		StaticPhysicsShapes& operator=(const StaticPhysicsShapes&) = delete;

		// Reads the scene again: its layers, every such body's transform, and shapes whose inputs changed.
		void Refresh();
		// As PhysicsWorld::GetLayers, from the last Refresh.
		const PhysicsLayers& GetLayers() const;
		// As PhysicsWorld::CollectShapes, over the bodies as of the last Refresh.
		PhysicsShapeSnapshot CollectShapes(const glm::vec3& min, const glm::vec3& max, float radius, const PhysicsQueryFilter& filter = {}, const std::function<bool(UUID)>& accept = {}) const;
		// As PhysicsWorld::RaycastAll, over the bodies as of the last Refresh.
		std::vector<RaycastHit> RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const PhysicsQueryFilter& filter = {}) const;
		// The bodies on layers of the mask that reach into a box of `halfSize` around the origin of `frame` (a rotation and a
		// translation), as of the last Refresh. Without `triangles` only the hash is worth reading, which is faster.
		StaticGeometry CollectGeometry(const glm::mat4& frame, const glm::vec3& halfSize, uint32_t layerMask, bool triangles = true) const;

	private:
		struct Impl;
		Scope<Impl> m_Impl;
	};

}
