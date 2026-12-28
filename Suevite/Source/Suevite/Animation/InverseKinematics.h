#pragma once

#include "Suevite/Animation/AnimationPose.h"

#include <glm/gtc/constants.hpp>

#include <optional>
#include <span>
#include <string>

namespace Suevite {

	struct IKChain;

	// Analytic IK solvers on a local pose and its model-space globals, which must be composed from that pose on
	// entry. They rewrite local rotations of the chain's joints, blended from the incoming pose by the request's
	// weight (clamped to 0..1), and leave `globals` composed from the result. Positions and directions are in model
	// space. Parent rotations are treated as rigid: a non-uniformly scaled parent makes the result approximate.

	enum class IKSolveResult : uint8_t
	{
		Solved,
		// Nothing to do: zero weight, no targets, or a target on the aiming joint (no direction to aim in).
		Unchanged,
		// A chain joint uses a fixed glTF matrix, which the pose cannot turn.
		FixedMatrix,
		// Zero-length bones, a fully folded chain, or an aiming axis that vanishes (a zero-scaled aiming joint); for an aim
		// chain, no joint with both a bone and a direction to its target (or targets that do not match the joints).
		Degenerate,
		// A non-finite request value or result; pose and globals are left as they were.
		NonFinite
	};
	// Why a solve failed, for diagnostics; empty for Solved and Unchanged.
	const char* DescribeIKResult(IKSolveResult result);

	// How far a joint may turn from its rest rotation (see IKChain::SwingAngle), in radians; TwistMin <= TwistMax, which
	// ResolveIKLimits guarantees.
	struct IKLimitRadians
	{
		float SwingAngle = glm::pi<float>();
		float TwistMin = -glm::pi<float>();
		float TwistMax = glm::pi<float>();
	};

	// What SolveTwoBoneIK solves: three joints and where the last one should go.
	struct TwoBoneIKRequest
	{
		// Each a descendant of the previous one (usually its child).
		uint32_t Upper = 0, Middle = 0, End = 0;
		glm::vec3 Target = glm::vec3(0);
		// The direction the middle joint bends toward; nullopt or zero keeps the animated bend (a straight chain then
		// bends toward +Z).
		std::optional<glm::vec3> Pole;
		// The end joint's model-space rotation; nullopt keeps its local rotation (it turns with the lower bone). Exact
		// unless the end joint itself is mirrored on Y or Z.
		std::optional<glm::quat> EndRotation;
		float Weight = 1.0f;
		// Empty, or what Upper and Middle may do, as FabrikIKRequest::Limits; each joint must then be the previous one's child.
		std::span<const IKLimitRadians> Limits = {};
		// What End may do, about EndBoneAxis; nullopt leaves it free.
		std::optional<IKLimitRadians> EndLimit = std::nullopt;
	};
	// Turns `Upper` and bends `Middle` so `End` reaches the target. Targets beyond the chain's reach (or closer than
	// the difference of its bones) leave it stretched (or folded) toward them, just short of straight (or of fully
	// folded). With Limits that solution is brought inside them, and where that takes the end off the target, the limited
	// solve of SolveFabrikIK continues from there.
	[[nodiscard]] IKSolveResult SolveTwoBoneIK(const MeshSource& source, AnimationLocalPose& pose, std::vector<glm::mat4>& globals, const TwoBoneIKRequest& request);

	// What SolveLookAtIK solves: the joints that turn and where the aiming joint's axis should point.
	struct LookAtIKRequest
	{
		// The aiming joint, then the ancestors that share the turn (nearest first).
		std::span<const uint32_t> Joints;
		// The aiming direction in the aiming joint's local space.
		glm::vec3 Axis = glm::vec3(0, 0, 1);
		glm::vec3 Target = glm::vec3(0);
		// The largest turn away from the animated aim.
		float MaxAngleRadians = glm::pi<float>();
		float Weight = 1.0f;
	};
	// Turns the joints so the aiming joint's axis points at the target. Each joint takes an equal share of the turn
	// still left, outermost first, so the aim is exact within MaxAngleRadians.
	[[nodiscard]] IKSolveResult SolveLookAtIK(const MeshSource& source, AnimationLocalPose& pose, std::vector<glm::mat4>& globals, const LookAtIKRequest& request);

	// What SolveFabrikIK solves: a chain of joints and where its last one should go.
	struct FabrikIKRequest
	{
		// The chain root first, each joint followed by its child, ending with the joint that reaches (at least two).
		std::span<const uint32_t> Joints;
		glm::vec3 Target = glm::vec3(0);
		// The side a straight chain is nudged toward before solving, when its end is not at the target; nullopt or zero
		// picks one (+Z, else X or Y). A bent chain keeps its animated bend.
		std::optional<glm::vec3> Pole;
		// The last joint's model-space rotation; nullopt keeps its local rotation.
		std::optional<glm::quat> EndRotation;
		float Weight = 1.0f;
		// Empty, or one per joint but the last: what each may do. Measured about its bone, the direction of its child at
		// rest; a joint whose child lies on it has no bone and stays free.
		std::span<const IKLimitRadians> Limits;
		// The target is where the animation already has the end, give or take rounding: a straight chain stays straight, as
		// the solve is only there to bring the pose inside Limits.
		bool Settled = false;
		// What the last joint may do, about EndBoneAxis; nullopt leaves it free.
		std::optional<IKLimitRadians> EndLimit = std::nullopt;
	};
	// Iterations SolveFabrikIK runs at most, and how close (a fraction of the chain's length) ends them early.
	inline constexpr uint32_t FabrikMaxIterations = 32;
	inline constexpr float FabrikTolerance = 1e-4f;
	// Sweeps of a limited chain's joints after the passes.
	inline constexpr uint32_t FabrikLimitedSweeps = 32;
	// Bends every joint but the last (FABRIK, Aristidou and Lasenby 2011) so the last one reaches the target, starting from
	// the animated pose. Without Limits a target beyond the chain's reach leaves it straight toward the target. With them,
	// passes place bones backward against the next joint's cone and forward in rotations, limiting each joint; sweeps of
	// single-joint turns (cyclic coordinate descent) follow, and the pose that came closest wins, so the chain ends inside
	// them. A target they allow is nearly always reached, but it can fall short: under about 2% of the chain's length for
	// targets inside the limits and about 7% at their edge, as measured. Limits apply at full weight: a lower one blends with
	// the animated rotations, which may lie outside them.
	[[nodiscard]] IKSolveResult SolveFabrikIK(const MeshSource& source, AnimationLocalPose& pose, std::vector<glm::mat4>& globals, const FabrikIKRequest& request);

	// What a TwoBone or Fabrik chain's settings let its joints do.
	struct ResolvedIKLimits
	{
		// One per joint but the last, or empty when nothing limits any of them.
		std::vector<IKLimitRadians> Turned;
		// The last joint's own JointLimits entry (the chain's common limits are not for it), when it limits anything.
		std::optional<IKLimitRadians> End;

		bool Empty() const { return Turned.empty() && !End; }
	};
	// Reads the limits of `chain`, whose joints are `joints` (as ResolveIKChain fills them for a chain that reaches).
	// outProblems gets JointLimits entries that name none of them, and limits past what ComponentRegistry validates (written
	// by C++), which leave their joint free.
	[[nodiscard]] ResolvedIKLimits ResolveIKLimits(const MeshSource& source, const IKChain& chain, std::span<const uint32_t> joints, std::vector<std::string>& outProblems);
	// What a chain joint's limits are measured about, in its own space (unit): the direction of `child` at rest, zero when it
	// lies on the joint.
	glm::vec3 RestBoneAxis(const MeshSource& source, uint32_t node, uint32_t child);
	// The same for the last joint of a chain: toward its first child that is not on it (a foot's toes), else on along the bone
	// that ends in it. Zero when it has neither.
	glm::vec3 EndBoneAxis(const MeshSource& source, uint32_t node);
	// A rotation relative to the rest rotation as the limits read it: turned by Twist about the bone, then swung.
	struct IKSwingTwist
	{
		glm::quat Swing = glm::quat(1, 0, 0, 0);
		float SwingAngle = 0;
		// -pi..pi.
		float Twist = 0;
	};
	IKSwingTwist SplitSwingTwist(const glm::quat& rotation, const glm::quat& rest, const glm::vec3& axis);

	// What SolveAimChainIK solves: a chain of joints, each turned so its child points at a target (spring bones).
	struct AimChainIKRequest
	{
		// The joints, parent first, each followed by its child; the last entry is the tip, which does not turn.
		std::span<const uint32_t> Joints;
		// The point each joint's child should lie toward (model space; one per joint but the tip).
		std::span<const glm::vec3> Targets;
		float Weight = 1.0f;
	};
	// Turns the joints parent first so each one's child lies toward its target. Joints whose bone or target direction
	// vanishes keep their rotation; Degenerate when none could turn.
	[[nodiscard]] IKSolveResult SolveAimChainIK(const MeshSource& source, AnimationLocalPose& pose, std::vector<glm::mat4>& globals, const AimChainIKRequest& request);

	// Fills outJoints with the joints `chain` drives on `source` (TwoBone: upper, middle, end; LookAt: the aiming joint,
	// then its ancestors; Fabrik: the ChainLength-th ancestor first, down to the end joint; ChainLength clamped to
	// 1..MaxChainLength) and returns empty, or returns why it cannot (an empty or unknown joint, too few ancestors, a
	// fixed-matrix joint) and leaves outJoints empty.
	[[nodiscard]] std::string ResolveIKChain(const MeshSource& source, const IKChain& chain, std::vector<uint32_t>& outJoints);

	// The shortest rotation turning unit vector `from` onto unit vector `to`.
	glm::quat RotationBetween(const glm::vec3& from, const glm::vec3& to);
	// The rotation part of a model-space node transform: scale removed, and a mirroring moved into X (as
	// Math::DecomposeTransform does), so a mirrored transform still yields a proper rotation.
	glm::quat GlobalRotation(const glm::mat4& transform);

}
