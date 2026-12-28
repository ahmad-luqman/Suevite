#include "Suevite/Scene/DecalMarks.h"

#include "Suevite/Core/Base.h"
#include "Suevite/Math/Math.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Suevite {

	glm::quat DecalMarks::GetRotation(const glm::vec3& normal, float angle)
	{
		// Decals project along -Z, so +Z is what the surface faces.
		const glm::vec3 z = glm::normalize(normal);
		const glm::vec3 up = std::abs(z.y) > 0.99f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		const glm::vec3 x = glm::normalize(glm::cross(up, z));
		// The yaw's sine and cosine are the same on every platform; here they turn about Z.
		const glm::quat yaw = Math::YawRotation(angle);
		return glm::normalize(glm::quat_cast(glm::mat3(x, glm::cross(z, x), z)) * glm::quat(yaw.w, 0.0f, 0.0f, yaw.y));
	}

	bool DecalMarks::Moves(Entity entity)
	{
		const auto* body = entity.TryGetComponent<RigidBodyComponent>();
		return (body && body->Type != RigidBodyType::Static) || entity.HasComponent<CharacterControllerComponent>();
	}

	void DecalMarks::Add(Scene& scene, Entity decal, Settings settings)
	{
		SV_CORE_ASSERT(decal.HasComponent<DecalComponent>(), "a mark is a decal");
		// Those that went with what they were on no longer count.
		std::erase_if(m_Marks, [&](const Mark& mark) { return !scene.GetEntityByUUID(mark.Entity); });
		size_t count = GetCount(settings.Group) + 1;
		for (auto mark = m_Marks.begin(); mark != m_Marks.end() && count > settings.Limit;)
		{
			if (mark->Options.Group != settings.Group)
			{
				++mark;
				continue;
			}
			scene.DestroyEntity(scene.GetEntityByUUID(mark->Entity));
			mark = m_Marks.erase(mark);
			count--;
		}
		m_Marks.push_back({ .Entity = decal.GetUUID(), .Options = std::move(settings) });
	}

	void DecalMarks::Update(Scene& scene, float deltaTime)
	{
		std::erase_if(m_Marks, [&](Mark& mark) {
			const Entity entity = scene.GetEntityByUUID(mark.Entity);
			auto* decal = entity ? entity.TryGetComponent<DecalComponent>() : nullptr;
			if (!decal)
				return true;
			if (mark.Options.Lifetime <= 0.0f)
				return false;
			mark.Age += deltaTime;
			const float left = mark.Options.Lifetime - mark.Age;
			if (left <= 0.0f)
			{
				scene.DestroyEntity(entity);
				return true;
			}
			if (left < mark.Options.FadeTime)
			{
				if (mark.Opacity < 0.0f)
					mark.Opacity = decal->Opacity;
				decal->Opacity = mark.Opacity * left / mark.Options.FadeTime;
			}
			return false;
		});
	}

	size_t DecalMarks::GetCount(std::string_view group) const
	{
		return static_cast<size_t>(std::ranges::count_if(m_Marks, [&](const Mark& mark) { return mark.Options.Group == group; }));
	}

}
