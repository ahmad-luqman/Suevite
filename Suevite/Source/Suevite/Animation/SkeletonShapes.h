#pragma once

#include "Suevite/Asset/MeshSource.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace Suevite {

	struct IKChain;

	// What one joint of an IK chain may do and what it does, as lines to draw in model space.
	struct JointLimitShape
	{
		uint32_t Node = 0;
		glm::vec3 Origin = glm::vec3(0);
		// Where its bone ends now.
		glm::vec3 BoneEnd = glm::vec3(0);
		// The closed rim of the cone its bone may swing in, as wide as the bone is long; empty when nothing limits the swing.
		std::vector<glm::vec3> Cone;
		// The arc of the twist it may take, across the middle of the bone as it points now, and a point on that circle for the
		// twist it has; empty when nothing limits the twist.
		std::vector<glm::vec3> Twist;
		glm::vec3 TwistCenter = glm::vec3(0);
		glm::vec3 TwistNow = glm::vec3(0);
		bool SwingInside = true;
		bool TwistInside = true;
	};

	// How a skeleton preview looks at its joints: orthographic, turning about their middle.
	struct SkeletonCamera
	{
		// Radians. At zero it looks along -Z, at a model that faces +Z as glTF ones do.
		float Yaw = 0.5f;
		float Pitch = 0.2f;
		float Zoom = 1.0f;

		static constexpr float MaxPitch = 1.5f;
		static constexpr float MinZoom = 0.25f, MaxZoom = 20.0f;

		// Turns by a drag of `pixels`.
		void Orbit(const glm::vec2& pixels);
		// Closer for each step above 0, farther below.
		void Move(float steps);
	};

	// Pure geometry behind the editor's animation helpers (headless, so tests cover it).
	namespace SkeletonShapes {
		// The joints of `chain` that anything limits, on a pose of `source` (model space, one matrix per node). Empty for a
		// chain that does not resolve, a LookAt chain or a pose that does not fit.
		std::vector<JointLimitShape> IKLimits(const MeshSource& source, const IKChain& chain, std::span<const glm::mat4> globals);

		// The nodes a preview shows: the skins' joints, or every node of a model without skins.
		std::vector<uint32_t> ShownNodes(const MeshSource& source);
		// The nearest ancestor of `node` that is shown too, or -1: what its bone is drawn from.
		int32_t ShownParent(const MeshSource& source, std::span<const uint32_t> shown, uint32_t node);

		// Where each node is at rest, in model space.
		std::vector<glm::vec3> RestPositions(const MeshSource& source);
		// Where the nodes go when they are turned as `rotations` says (model space, one per node) at their rest distances: a rest
		// pose with a joint map's offsets. Empty when the counts differ or the rest pose is not finite.
		std::vector<glm::vec3> TurnedPositions(const MeshSource& source, std::span<const glm::quat> rotations);

		// Pixels from the top left of a picture of `size`, and how near each position is (larger: nearer). What is shown of
		// `framed` fills the picture at Zoom 1, so an animated skeleton keeps its size.
		std::vector<glm::vec3> Project(std::span<const glm::vec3> positions, std::span<const glm::vec3> framed, std::span<const uint32_t> shown, const SkeletonCamera& camera, const glm::vec2& size);
		// The shown node nearest to `at` within `radius` pixels (the one in front on ties), or -1.
		int32_t Pick(std::span<const glm::vec3> projected, std::span<const uint32_t> shown, const glm::vec2& at, float radius);
	}

}
