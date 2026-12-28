#include "Suevite/Animation/AnimationSystem.h"

#include "Suevite/Math/Math.h"
#include "Suevite/Physics/PhysicsWorld.h"
#include "Suevite/Physics/RagdollRules.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <algorithm>
#include <map>
#include <optional>

namespace Suevite {

	void AnimationSystem::ClearRagdollPose(Entity entity)
	{
		if (!entity || entity.GetScene() != &m_Scene)
			return;
		if (auto it = m_Playback.find(entity.GetUUID()); it != m_Playback.end())
			DropOverlay(it->second, &Playback::RagdollOverlay);
	}

	void AnimationSystem::RefreshRagdollPoses()
	{
		ApplyRagdolls();
	}

	void AnimationSystem::ApplyRagdolls()
	{
		auto* physics = m_Scene.GetPhysicsWorld();
		// Rejecting an unsupported hierarchy ends contacts, whose callbacks can erase any playback.
		// Snapshot only rigs needing this pass, keeping ordinary animation-only crowds out of the work list.
		std::vector<UUID> order;
		for (const auto& [id, playback] : m_Playback)
			if (!playback.RagdollOverlay.empty() || (physics && physics->HasRagdollPose(m_Scene.GetEntityByUUID(id))))
				order.push_back(id);
		for (UUID id : order)
		{
			auto found = m_Playback.find(id);
			if (found == m_Playback.end())
				continue;
			auto& playback = found->second;
			const bool hadOverlay = !playback.RagdollOverlay.empty();
			playback.RagdollOverlay.clear();
			Entity entity = m_Scene.GetEntityByUUID(id);
			const std::optional<RagdollPose> pose = entity && physics ? physics->GetRagdollPose(entity) : std::nullopt;
			if (!pose || pose->Source != playback.Source || pose->Weight <= 0)
			{
				if (hadOverlay)
					Finish(playback);
				continue;
			}
			const float weight = pose->Weight;
			const bool ownsRoot = physics->RagdollOwnsRoot(entity);
			if (ownsRoot)
			{
				playback.IKOverlay.clear();
				playback.SpringOverlay.clear();
				ResetSpringBones(entity);
			}
			auto rejectPose = [&] {
				Finish(playback);
				// Do not read playback after this: contact callbacks may remove its Animator or entity.
				physics->RejectRagdollPose(entity);
			};
			AnimationLocalPose physical = playback.Pose;
			// A rig below an animated root hangs from it and blends back to it, IK included (a rig that owns its root just
			// cleared IK).
			ApplyOverlay(physical, playback.IKOverlay);
			const AnimationLocalPose animated = weight < 1.0f ? physical : AnimationLocalPose{};
			std::vector<glm::mat4> globals;
			if (!ComposeAnimationPose(*playback.Source, physical, globals))
			{
				rejectPose();
				continue;
			}
			// The root body is where the last fixed step put it and the entity may have moved on since, so the limbs are placed
			// relative to it and hung from the animated root, which stays the animation's.
			const glm::mat4 anchor = ownsRoot || pose->Joints.empty() ? glm::mat4(1) : globals[pose->Joints.front().first] * glm::inverse(pose->Joints.front().second);
			// Where the simulated joints are, and where the animation has those that follow it.
			std::map<uint32_t, glm::mat4> simulated, followed;
			for (size_t i = 0; i < pose->Joints.size(); i++)
			{
				const auto& [node, matrix] = pose->Joints[i];
				if (pose->Kinematic[i])
					followed.emplace(node, globals[node]);
				else
					simulated.emplace(node, ownsRoot ? matrix : anchor * matrix);
			}
			// Composes the pose with the joints of `placed` where they are, turning their local transforms to it.
			const auto place = [&](const std::map<uint32_t, glm::mat4>& placed) {
				bool valid = true;
				for (uint32_t node : playback.Source->NodeOrder)
				{
					const int32_t parent = playback.Source->Nodes[node].Parent;
					const glm::mat4 parentWorld = parent < 0 ? glm::mat4(1) : globals[parent];
					auto& local = physical.Nodes[node];
					if (auto it = placed.find(node); it != placed.end())
					{
						globals[node] = it->second;
						valid = DecomposeRagdollTransform(glm::inverse(parentWorld) * globals[node], local.Translation, local.Rotation, local.Scale) && valid;
					}
					else
						globals[node] = parentWorld * (playback.Source->Nodes[node].HasMatrix ? playback.Source->Nodes[node].Matrix : Math::ComposeTransform(local.Translation, local.Rotation, local.Scale));
				}
				return valid;
			};
			// A joint that follows the animation needs placing only where a simulated one above it would carry it off. The others
			// stay out of the overlay, so inverse kinematics and springs still turn them.
			std::erase_if(followed, [&](const auto& joint) {
				return std::ranges::none_of(simulated, [&](const auto& moved) { return IsAncestor(*playback.Source, moved.first, joint.first); });
			});
			std::map<uint32_t, glm::mat4> placed = simulated;
			placed.insert(followed.begin(), followed.end());
			bool valid = place(placed);
			// Blend local transforms, preserving the skeleton's hierarchy during the get-up transition.
			if (valid && weight < 1.0f)
			{
				for (const auto& [node, matrix] : simulated)
				{
					auto& local = physical.Nodes[node];
					const auto& target = animated.Nodes[node];
					local.Translation = glm::mix(target.Translation, local.Translation, weight);
					local.Scale = glm::mix(target.Scale, local.Scale, weight);
					local.Rotation = Math::Slerp(target.Rotation, local.Rotation, weight);
				}
				// What follows the animation is where it was, whatever the blend made of the joints above it.
				if (!followed.empty())
					valid = place(followed);
			}
			if (!valid)
			{
				rejectPose();
				continue;
			}
			for (const auto& [node, matrix] : placed)
				playback.RagdollOverlay.push_back({ node, physical.Nodes[node] });
			Finish(playback);
		}
	}

}
