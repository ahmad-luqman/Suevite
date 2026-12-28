#pragma once

#include "Suevite/Scene/Entity.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	class Scene;

	// The decals that scripts leave where something hit (Lua's Scene.AddDecal): fades them out and destroys them when their
	// time is up, and keeps each group to its limit. They belong to the play session, not to the script that placed them,
	// as an arrow is gone long before its hole.
	class DecalMarks
	{
	public:
		struct Settings
		{
			std::string Group;
			// Past it, the group's oldest mark is destroyed.
			uint32_t Limit = 64;
			// Seconds until it is gone, the last FadeTime of them fading; 0 stays.
			float Lifetime = 0.0f;
			float FadeTime = 1.0f;
		};

		// The rotation of a decal on a surface facing `normal` (of any length but 0): the picture's top points up on walls and to
		// -Z on floors and ceilings, then turns counterclockwise by `angle` radians.
		static glm::quat GetRotation(const glm::vec3& normal, float angle);
		// Whether a mark on this entity must be its child to stay in place on it.
		static bool Moves(Entity entity);

		// Takes over an entity with a Decal component.
		void Add(Scene& scene, Entity decal, Settings settings);
		void Update(Scene& scene, float deltaTime);
		void Clear() { m_Marks.clear(); }

		size_t GetCount(std::string_view group) const;

	private:
		struct Mark
		{
			UUID Entity = 0;
			Settings Options;
			float Age = 0.0f;
			// When the fade began.
			float Opacity = -1.0f;
		};
		// Oldest first.
		std::vector<Mark> m_Marks;
	};

}
