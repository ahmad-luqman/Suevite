#include "Suevite/Animation/SkeletonShapes.h"

#include "Suevite/Animation/AnimationPose.h"
#include "Suevite/Animation/InverseKinematics.h"
#include "Suevite/Math/Math.h"
#include "Suevite/Scene/Components.h"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace Suevite {

	namespace {
		constexpr int ConeSegments = 32;
		constexpr int TwistSegments = 24;
		// How wide the twist's arc is, as a share of the bone's length.
		constexpr float TwistRadius = 0.25f;
		// What rounding may put a joint outside a limit it was brought to.
		constexpr float LimitTolerance = 1e-3f;

		glm::vec3 Across(const glm::vec3& axis)
		{
			const glm::vec3 other = std::abs(axis.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
			return glm::normalize(glm::cross(axis, other));
		}
	}

	void SkeletonCamera::Orbit(const glm::vec2& pixels)
	{
		constexpr float RadiansPerPixel = 0.01f;
		Yaw = std::remainder(Yaw - pixels.x * RadiansPerPixel, glm::two_pi<float>());
		Pitch = std::clamp(Pitch + pixels.y * RadiansPerPixel, -MaxPitch, MaxPitch);
	}

	void SkeletonCamera::Move(float steps)
	{
		Zoom = std::clamp(Zoom * std::pow(1.15f, steps), MinZoom, MaxZoom);
	}

	std::vector<JointLimitShape> SkeletonShapes::IKLimits(const MeshSource& source, const IKChain& chain, std::span<const glm::mat4> globals)
	{
		std::vector<JointLimitShape> shapes;
		std::vector<uint32_t> joints;
		if (chain.Type == IKChainType::LookAt || globals.size() != source.Nodes.size() || !ResolveIKChain(source, chain, joints).empty())
			return shapes;
		std::vector<std::string> problems;
		const ResolvedIKLimits limits = ResolveIKLimits(source, chain, joints, problems);
		const auto add = [&](uint32_t node, const glm::vec3& axis, float length, const IKLimitRadians& limit) {
			const bool swings = limit.SwingAngle < glm::pi<float>() - LimitTolerance;
			const bool twists = limit.TwistMin > -glm::pi<float>() + LimitTolerance || limit.TwistMax < glm::pi<float>() - LimitTolerance;
			if ((!swings && !twists) || axis == glm::vec3(0) || !(length > 0) || !Math::IsFinite(globals[node]))
				return;
			// Read back from the pose as the solver sees it: turned from its rest rotation, in its parent's space.
			const int32_t parent = source.Nodes[node].Parent;
			const glm::mat4 above = parent < 0 ? glm::mat4(1) : globals[static_cast<size_t>(parent)];
			if (!Math::IsFinite(above) || std::abs(glm::determinant(glm::mat3(above))) < 1e-12f)
				return;
			const glm::quat rest = source.Nodes[node].Rotation;
			const IKSwingTwist now = SplitSwingTwist(GlobalRotation(glm::inverse(above) * globals[node]), rest, axis);
			const auto direction = [&](const glm::vec3& local) {
				const glm::vec3 turned = glm::mat3(above) * (rest * local);
				const float size = glm::length(turned);
				return size > 0 ? turned / size : glm::vec3(0);
			};
			JointLimitShape shape;
			shape.Node = node;
			shape.Origin = glm::vec3(globals[node][3]);
			shape.BoneEnd = shape.Origin + direction(now.Swing * axis) * length;
			shape.SwingInside = !swings || now.SwingAngle <= limit.SwingAngle + LimitTolerance;
			shape.TwistInside = !twists || (now.Twist >= limit.TwistMin - LimitTolerance && now.Twist <= limit.TwistMax + LimitTolerance);
			const glm::vec3 side = Across(axis);
			if (swings)
				for (int i = 0; i <= ConeSegments; i++)
				{
					const glm::vec3 about = glm::angleAxis(glm::two_pi<float>() * static_cast<float>(i % ConeSegments) / ConeSegments, axis) * side;
					shape.Cone.push_back(shape.Origin + direction(glm::angleAxis(limit.SwingAngle, about) * axis) * length);
				}
			if (twists)
			{
				shape.TwistCenter = (shape.Origin + shape.BoneEnd) * 0.5f;
				const auto at = [&](float twist) { return shape.TwistCenter + direction(now.Swing * (glm::angleAxis(twist, axis) * side)) * (length * TwistRadius); };
				for (int i = 0; i <= TwistSegments; i++)
					shape.Twist.push_back(at(glm::mix(limit.TwistMin, limit.TwistMax, static_cast<float>(i) / TwistSegments)));
				shape.TwistNow = at(now.Twist);
			}
			shapes.push_back(std::move(shape));
		};
		for (size_t i = 0; i < limits.Turned.size(); i++)
			add(joints[i], RestBoneAxis(source, joints[i], joints[i + 1]), glm::distance(glm::vec3(globals[joints[i]][3]), glm::vec3(globals[joints[i + 1]][3])), limits.Turned[i]);
		if (limits.End)
		{
			// The end's own bone may be short or missing, as a hand's is: drawn half as long as the one that leads to it.
			const float leading = glm::distance(glm::vec3(globals[joints[joints.size() - 2]][3]), glm::vec3(globals[joints.back()][3]));
			add(joints.back(), EndBoneAxis(source, joints.back()), leading * 0.5f, *limits.End);
		}
		return shapes;
	}

	std::vector<uint32_t> SkeletonShapes::ShownNodes(const MeshSource& source)
	{
		std::vector<bool> shown(source.Nodes.size(), source.Skins.empty());
		for (const MeshSkin& skin : source.Skins)
			for (const SkinJoint& joint : skin.Joints)
				if (joint.Node < shown.size())
					shown[joint.Node] = true;
		std::vector<uint32_t> nodes;
		for (uint32_t node = 0; node < shown.size(); node++)
			if (shown[node])
				nodes.push_back(node);
		return nodes;
	}

	int32_t SkeletonShapes::ShownParent(const MeshSource& source, std::span<const uint32_t> shown, uint32_t node)
	{
		for (int32_t parent = source.Nodes[node].Parent; parent >= 0; parent = source.Nodes[static_cast<size_t>(parent)].Parent)
			if (std::ranges::binary_search(shown, static_cast<uint32_t>(parent)))
				return parent;
		return -1;
	}

	std::vector<glm::vec3> SkeletonShapes::RestPositions(const MeshSource& source)
	{
		std::vector<glm::mat4> globals;
		std::vector<glm::vec3> positions;
		if (EvaluateAnimation(source, nullptr, 0, globals))
			for (const glm::mat4& node : globals)
				positions.emplace_back(node[3]);
		return positions;
	}

	std::vector<glm::vec3> SkeletonShapes::TurnedPositions(const MeshSource& source, std::span<const glm::quat> rotations)
	{
		std::vector<glm::mat4> globals;
		if (rotations.size() != source.Nodes.size() || !EvaluateAnimation(source, nullptr, 0, globals))
			return {};
		std::vector<glm::vec3> positions(globals.size());
		for (const uint32_t node : source.NodeOrder)
		{
			const int32_t parent = source.Nodes[node].Parent;
			positions[node] = glm::vec3(globals[node][3]);
			if (parent < 0)
				continue;
			const auto above = static_cast<size_t>(parent);
			positions[node] = positions[above] + rotations[above] * (glm::inverse(GlobalRotation(globals[above])) * glm::vec3(globals[node][3] - globals[above][3]));
		}
		return positions;
	}

	std::vector<glm::vec3> SkeletonShapes::Project(std::span<const glm::vec3> positions, std::span<const glm::vec3> framed, std::span<const uint32_t> shown, const SkeletonCamera& camera, const glm::vec2& size)
	{
		AABB bounds;
		for (const uint32_t node : shown)
			if (node < framed.size())
				bounds.Expand(framed[node]);
		const glm::vec3 center = bounds.IsValid() ? bounds.GetCenter() : glm::vec3(0);
		const float radius = bounds.IsValid() ? std::max(glm::length(bounds.Max - bounds.Min) * 0.5f, 1e-4f) : 1.0f;
		const glm::quat view = glm::angleAxis(camera.Pitch, glm::vec3(1, 0, 0)) * glm::angleAxis(-camera.Yaw, glm::vec3(0, 1, 0));
		const float scale = std::min(size.x, size.y) * 0.45f / radius * camera.Zoom;
		std::vector<glm::vec3> projected;
		projected.reserve(positions.size());
		for (const glm::vec3& position : positions)
		{
			const glm::vec3 seen = view * (position - center);
			projected.emplace_back(size.x * 0.5f + seen.x * scale, size.y * 0.5f - seen.y * scale, seen.z);
		}
		return projected;
	}

	int32_t SkeletonShapes::Pick(std::span<const glm::vec3> projected, std::span<const uint32_t> shown, const glm::vec2& at, float radius)
	{
		// Joints this close to each other on screen count as tied, and the one in front is meant.
		constexpr float Tie = 1.0f;
		int32_t picked = -1;
		float nearest = radius;
		for (const uint32_t node : shown)
		{
			if (node >= projected.size())
				continue;
			const float distance = glm::distance(glm::vec2(projected[node]), at);
			if (distance > radius)
				continue;
			const bool tied = picked >= 0 && std::abs(distance - nearest) < Tie;
			if (picked < 0 || (tied ? projected[node].z > projected[static_cast<size_t>(picked)].z : distance < nearest))
			{
				picked = static_cast<int32_t>(node);
				nearest = distance;
			}
		}
		return picked;
	}

}
