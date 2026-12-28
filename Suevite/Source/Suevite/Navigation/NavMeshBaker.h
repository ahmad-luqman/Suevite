#pragma once

#include "Suevite/Asset/NavMeshData.h"
#include "Suevite/Core/Base.h"
#include "Suevite/Core/UUID.h"

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

namespace Suevite {

	class Entity;
	class Scene;
	class StaticPhysicsShapes;
	struct NavMeshComponent;

	// Checks a NavMesh's ranges: the problem, naming the field, or empty.
	std::string ValidateNavMesh(const NavMeshComponent& component);

	// Measures where agents can stand on the static colliders in a NavMesh's box, with Recast: tile by tile on the job system.
	// Needs no GPU, and the scene may be playing. Null with the reason in outError, also when nothing there can be stood on. The
	// same colliders give the same mesh.
	Ref<const NavMeshData> BakeNavMesh(Scene& scene, Entity entity, std::string& outError);

	struct BakedNavMesh
	{
		UUID Entity = 0;
		Ref<const NavMeshData> Mesh;
	};
	// Every enabled NavMesh of the scene, by UUID; nullopt when one fails or there is none.
	std::optional<std::vector<BakedNavMesh>> BakeNavMeshes(Scene& scene, std::string& outError);

	// What keeps a NavMesh from being right, continuing "This NavMesh ...": not baked, or its box, agents or the colliders in it
	// changed since. Empty when nothing does. `shapes` is the scene's; without it, colliders are not looked at.
	std::string DescribeNavMeshProblem(Entity entity, const NavMeshData* mesh, const StaticPhysicsShapes* shapes);

}
