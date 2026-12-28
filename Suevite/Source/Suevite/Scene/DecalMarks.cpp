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

	Entity DecalMarks::Attach(Scene& scene, Entity decal, Entity target)
	{
		const glm::mat4 world = scene.GetWorldTransform(target);
		glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
		const float smallest = std::min({ scale.x, scale.y, scale.z }), largest = std::max({ scale.x, scale.y, scale.z });
		if (!(smallest > 1e-6f) || !std::isfinite(largest))
			return {};
		if (largest - smallest <= largest * 1e-4f)
		{
			scene.SetParent(decal, target, true);
			return {};
		}
		glm::mat3 axes(world);
		if (glm::determinant(axes) < 0.0f)
			scale.x = -scale.x;
		for (glm::length_t axis = 0; axis < 3; axis++)
			axes[axis] /= scale[axis];
		const TransformComponent placed = decal.GetTransform();
		Entity mount = scene.CreateEntity("Decal Mount");
		scene.SetParent(mount, target, false);
		scene.SetParent(decal, mount, false);
		mount.GetTransform().Translation = glm::vec3(glm::inverse(world) * glm::vec4(placed.Translation, 1.0f));
		mount.GetTransform().Scale = 1.0f / scale;
		decal.GetTransform().Translation = glm::vec3(0.0f);
		decal.GetTransform().Rotation = glm::normalize(glm::conjugate(glm::quat_cast(axes)) * placed.Rotation);
		return mount;
	}

	void DecalMarks::Destroy(Scene& scene, const Mark& mark)
	{
		for (const UUID id : { mark.Entity, mark.Mount })
			if (const Entity entity = scene.GetEntityByUUID(id))
				scene.DestroyEntity(entity);
	}

	bool DecalMarks::IsReleased(Scene& scene, const Mark& mark)
	{
		const Entity entity = scene.GetEntityByUUID(mark.Entity);
		if (!entity)
			// A script may have destroyed the decal alone.
			Destroy(scene, mark);
		return !entity || !entity.HasComponent<DecalComponent>();
	}

	void DecalMarks::Add(Scene& scene, Entity decal, Settings settings, Entity mount)
	{
		SV_CORE_ASSERT(decal.HasComponent<DecalComponent>(), "a mark is a decal");
		std::erase_if(m_Marks, [&](const Mark& mark) { return IsReleased(scene, mark); });
		size_t count = GetCount(settings.Group) + 1;
		for (auto mark = m_Marks.begin(); mark != m_Marks.end() && count > settings.Limit;)
		{
			if (mark->Options.Group != settings.Group)
			{
				++mark;
				continue;
			}
			Destroy(scene, *mark);
			mark = m_Marks.erase(mark);
			count--;
		}
		m_Marks.push_back({ .Entity = decal.GetUUID(), .Mount = mount ? mount.GetUUID() : UUID(0), .Options = std::move(settings) });
	}

	void DecalMarks::Update(Scene& scene, float deltaTime)
	{
		std::erase_if(m_Marks, [&](Mark& mark) {
			if (IsReleased(scene, mark))
				return true;
			if (mark.Options.Lifetime <= 0.0f)
				return false;
			mark.Age += deltaTime;
			const float left = mark.Options.Lifetime - mark.Age;
			if (left <= 0.0f)
			{
				Destroy(scene, mark);
				return true;
			}
			if (left < mark.Options.FadeTime)
			{
				auto& decal = scene.GetEntityByUUID(mark.Entity).GetComponent<DecalComponent>();
				if (mark.Opacity < 0.0f)
					mark.Opacity = decal.Opacity;
				decal.Opacity = mark.Opacity * left / mark.Options.FadeTime;
			}
			return false;
		});
	}

	size_t DecalMarks::GetCount(std::string_view group) const
	{
		return static_cast<size_t>(std::ranges::count_if(m_Marks, [&](const Mark& mark) { return mark.Options.Group == group; }));
	}

}
