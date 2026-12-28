#include "Suevite/Animation/SpringBones.h"

#include "Suevite/Animation/InverseKinematics.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Scene/Components.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace Suevite {

	// Semi-implicit Euler integration of the pull is stable while stiffness * substep² stays below 4; keep a wide margin.
	static_assert(SpringChain::MaxStiffness / (SpringStepRate * SpringStepRate) < 1.0f, "the stiffest spring must stay stable at the longest substep");

	namespace {
		constexpr float Epsilon = 1e-6f;
		// How close a swept sphere comes to a surface: above the rounding of positions at a few hundred meters.
		constexpr float SpringContactGap = 1e-4f;

		// `point` moved to `length` from `head` along its direction; along `fallback`'s direction when it sits on the
		// head.
		glm::vec3 KeepLength(const glm::vec3& head, const glm::vec3& point, float length, const glm::vec3& fallback)
		{
			glm::vec3 offset = point - head;
			if (glm::length(offset) < Epsilon)
				offset = fallback - head;
			if (glm::length(offset) < Epsilon)
				return head;
			return head + glm::normalize(offset) * length;
		}

		// `candidate`, or (when it vanishes) a direction across `along`, unnormalized.
		glm::vec3 AcrossIfVanished(glm::vec3 candidate, const glm::vec3& along)
		{
			for (const glm::vec3 fallback : { glm::vec3(0, 1, 0), glm::vec3(1, 0, 0) })
				if (glm::length(candidate) < Epsilon)
					candidate = glm::cross(along, fallback);
			return candidate;
		}

		// The point of the shape's axis (its segment A..B) nearest `point`.
		glm::vec3 ClosestOnAxis(const SpringCollisionShape& shape, const glm::vec3& point)
		{
			const glm::vec3 axis = shape.B - shape.A;
			const float lengthSquared = glm::dot(axis, axis);
			const float t = lengthSquared > 0 ? std::clamp(glm::dot(point - shape.A, axis) / lengthSquared, 0.0f, 1.0f) : 0.0f;
			return shape.A + axis * t;
		}

		// `point` pushed out of the shape grown by `radius`, or nullopt when it is outside already. A point on the shape's
		// axis leaves across `bone` (its bone's direction), which keeps it near its bone length.
		std::optional<glm::vec3> PushOut(const SpringCollisionShape& shape, const glm::vec3& point, float radius, const glm::vec3& bone)
		{
			const glm::vec3 closest = ClosestOnAxis(shape, point);
			const float reach = shape.Radius + radius;
			glm::vec3 offset = point - closest;
			const float distance = glm::length(offset);
			if (distance >= reach)
				return std::nullopt;
			if (distance < Epsilon)
			{
				const glm::vec3 axis = shape.B - shape.A;
				const float lengthSquared = glm::dot(axis, axis);
				// Across both the bone and a capsule's axis; failing that (parallel or vanishing), any direction across
				// whichever of the two is there.
				offset = AcrossIfVanished(lengthSquared > 0 ? glm::cross(axis, bone) : glm::vec3(0), lengthSquared > 0 ? axis : bone);
				if (glm::length(offset) < Epsilon)
					offset = glm::vec3(0, 1, 0);
			}
			return closest + glm::normalize(offset) * reach;
		}

		// Where a sphere of `radius` moving from `from` to `to` first touches the shape, by sphere tracing: the distance to
		// the surface is a step that cannot overshoot it, however thin the shape. Like the world's sweeps it does not
		// stop a sphere that starts inside and moves out. A sphere still grazing after the last step counts as clear: it ends
		// where the constraints put it, and the next substep's PushOut takes care of any overlap.
		std::optional<SpringSweepHit> SweepShape(const SpringCollisionShape& shape, float radius, const glm::vec3& from, const glm::vec3& to)
		{
			constexpr uint32_t Steps = 32;
			const float distance = glm::length(to - from);
			if (distance < Epsilon)
				return std::nullopt;
			const glm::vec3 direction = (to - from) / distance;
			const float reach = shape.Radius + radius;
			float travelled = 0;
			for (uint32_t i = 0; i < Steps && travelled <= distance; i++)
			{
				const glm::vec3 point = from + direction * travelled;
				const glm::vec3 offset = point - ClosestOnAxis(shape, point);
				const float separation = glm::length(offset);
				const float gap = separation - reach;
				if (gap <= SpringContactGap)
				{
					const glm::vec3 normal = separation < Epsilon ? -direction : offset / separation;
					if (glm::dot(direction, normal) >= 0)
						return std::nullopt;
					return SpringSweepHit{ .Fraction = travelled / distance, .Normal = normal };
				}
				travelled += gap;
			}
			return std::nullopt;
		}

		// The nearest of what the colliders and the world put between the two positions.
		std::optional<SpringSweepHit> FirstHit(const SpringSimulationRequest& request, const glm::vec3& from, const glm::vec3& to)
		{
			std::optional<SpringSweepHit> first = request.WorldSweep ? request.WorldSweep(from, to) : std::nullopt;
			for (const SpringCollisionShape& shape : request.Colliders)
				if (const auto hit = SweepShape(shape, request.Radius, from, to); hit && (!first || hit->Fraction < first->Fraction))
					first = hit;
			return first;
		}

		// The sphere's way from `from` toward `to`: up to what it meets, then along that surface with the rest of the move,
		// a little off it so the slide does not count as touching again.
		glm::vec3 SweepPoint(const SpringSimulationRequest& request, const glm::vec3& from, const glm::vec3& to)
		{
			glm::vec3 position = from, goal = to;
			for (uint32_t iteration = 0; iteration < SpringSweepIterations; iteration++)
			{
				const auto hit = FirstHit(request, position, goal);
				if (!hit)
					return goal;
				const glm::vec3 reached = glm::mix(position, goal, hit->Fraction);
				const glm::vec3 rest = goal - reached;
				position = reached + hit->Normal * SpringContactGap;
				goal = position + rest - hit->Normal * glm::dot(rest, hit->Normal);
			}
			return position;
		}

		// The nearest points of the segments a0..a1 and b0..b1, as fractions along each.
		std::pair<float, float> ClosestFractions(const glm::vec3& a0, const glm::vec3& a1, const glm::vec3& b0, const glm::vec3& b1)
		{
			const glm::vec3 a = a1 - a0, b = b1 - b0, between = a0 - b0;
			const float aa = glm::dot(a, a), bb = glm::dot(b, b), ab = glm::dot(a, b), ar = glm::dot(a, between), br = glm::dot(b, between);
			const auto onto = [](float along, float lengthSquared) { return lengthSquared > 0 ? std::clamp(along / lengthSquared, 0.0f, 1.0f) : 0.0f; };
			const float determinant = aa * bb - ab * ab;
			// Parallel (or vanishing) segments: any point of the overlap is as near, so from the far end of `a`, where a push
			// turns the bone most gently.
			const float first = determinant > Epsilon * aa * bb ? std::clamp((ab * br - ar * bb) / determinant, 0.0f, 1.0f) : 1.0f;
			const float second = onto(ab * first + br, bb);
			// Again from there, as the clamp may have moved it.
			return { aa > 0 ? onto(ab * second - ar, aa) : 0.0f, second };
		}

		// How the bone `head` to `end`, grown by `radius`, lies to the shape.
		SpringBoneContact TouchBone(const SpringCollisionShape& shape, const glm::vec3& head, const glm::vec3& end, float radius)
		{
			const auto [along, onAxis] = ClosestFractions(head, end, shape.A, shape.B);
			const glm::vec3 offset = glm::mix(head, end, along) - glm::mix(shape.A, shape.B, onAxis);
			const float distance = glm::length(offset);
			SpringBoneContact contact{ .Distance = distance - shape.Radius - radius, .Fraction = along };
			if (distance >= Epsilon)
				contact.Normal = offset / distance;
			else
			{
				// Through the axis: out across both, as PushOut does for a point.
				const glm::vec3 axis = shape.B - shape.A, bone = end - head;
				const bool capsule = glm::dot(axis, axis) > 0;
				const glm::vec3 across = AcrossIfVanished(capsule ? glm::cross(axis, bone) : glm::vec3(0), capsule ? axis : bone);
				contact.Normal = glm::length(across) < Epsilon ? glm::vec3(0, 1, 0) : glm::normalize(across);
			}
			return contact;
		}

		// What the bone is nearest to (or deepest inside) among the colliders and the world, no farther than `within`.
		std::optional<SpringBoneContact> NearestToBone(const SpringSimulationRequest& request, const glm::vec3& head, const glm::vec3& end, float within)
		{
			std::optional<SpringBoneContact> nearest = request.WorldBone ? request.WorldBone(head, end, within) : std::nullopt;
			for (const SpringCollisionShape& shape : request.Colliders)
				if (const SpringBoneContact contact = TouchBone(shape, head, end, request.Radius); contact.Distance <= within && (!nearest || contact.Distance < nearest->Distance))
					nearest = contact;
			return nearest;
		}

		// `end` swung about `head`, at its distance, just far enough toward `normal` that the bone's point at `fraction` lies
		// `height` along it from `head`; nullopt when no swing reaches that.
		std::optional<glm::vec3> SwingBone(const glm::vec3& head, const glm::vec3& end, const glm::vec3& normal, float fraction, float height)
		{
			const glm::vec3 bone = end - head;
			const float length = glm::length(bone);
			if (length < Epsilon)
				return end;
			const glm::vec3 direction = bone / length;
			const float along = glm::dot(direction, normal);
			const float arm = fraction * length;
			// At the first point itself a swing changes nothing.
			if (arm < Epsilon)
				return height <= 0 ? std::optional(end) : std::nullopt;
			const float wanted = height / arm;
			if (along >= wanted)
				return end;
			if (wanted > 1.0f)
				return std::nullopt;
			// Any side for a bone straight against the normal.
			const glm::vec3 side = glm::normalize(AcrossIfVanished(direction - normal * along, normal));
			return head + (normal * wanted + side * std::sqrt(std::max(1.0f - wanted * wanted, 0.0f))) * length;
		}

		// `end` swung about `head` out of what the bone is deepest inside, or nullopt when it is clear of everything or only a
		// move of `head` could clear it.
		std::optional<glm::vec3> PushBoneOut(const SpringSimulationRequest& request, const glm::vec3& head, const glm::vec3& end)
		{
			const auto contact = NearestToBone(request, head, end, 0);
			if (!contact || contact->Distance >= 0)
				return std::nullopt;
			float height = glm::dot(end - head, contact->Normal) * contact->Fraction - contact->Distance;
			// The bone's first point is where it is (the animation's or the bone's before). When that is inside, the rest can
			// only lie along the surface: rising out of it would stand every bone after the first on end.
			if (const auto start = NearestToBone(request, head, head, 0); start && start->Distance < 0)
				height = std::min(height, 0.0f);
			const auto swung = SwingBone(head, end, contact->Normal, contact->Fraction, height);
			return swung && *swung != end ? swung : std::nullopt;
		}

		// Where a bone moving from `fromHead`..`fromEnd` ends when its first point goes to `head` and its second wants to go to
		// `end`: conservative advancement, as SweepShape, with the farther-moving end's way as the step's bound, and then a
		// swing that keeps the point that touched on its side of the surface. nullopt when no swing does: the chain's head went
		// through what holds the bone, which lets go.
		std::optional<glm::vec3> SweepBone(const SpringSimulationRequest& request, const glm::vec3& fromHead, const glm::vec3& fromEnd, const glm::vec3& head, glm::vec3 end)
		{
			for (uint32_t iteration = 0; iteration < SpringSweepIterations; iteration++)
			{
				const float distance = std::max(glm::length(head - fromHead), glm::length(end - fromEnd));
				if (distance < Epsilon)
					return end;
				bool turned = false;
				float travelled = 0;
				for (uint32_t step = 0; step < SpringBoneSweepSteps && travelled <= distance; step++)
				{
					const float progress = travelled / distance;
					const glm::vec3 atHead = glm::mix(fromHead, head, progress), atEnd = glm::mix(fromEnd, end, progress);
					const auto contact = NearestToBone(request, atHead, atEnd, distance - travelled + SpringContactGap);
					if (!contact)
						break;
					if (contact->Distance > SpringContactGap)
					{
						travelled += contact->Distance;
						continue;
					}
					// The touching point must not end deeper than here; one that started inside may stay as deep and move out.
					const glm::vec3 touching = glm::mix(atHead, atEnd, contact->Fraction);
					const float height = glm::dot(touching - head, contact->Normal);
					if (glm::dot(end - head, contact->Normal) * contact->Fraction < height - SpringContactGap)
					{
						const std::optional<glm::vec3> swung = SwingBone(head, end, contact->Normal, contact->Fraction, height);
						if (!swung)
							return std::nullopt;
						end = *swung;
						turned = true;
						break;
					}
					// It slides along this or leaves it: on past it, in steps that end the move in time.
					travelled += std::max(contact->Distance, distance / 8.0f);
				}
				if (!turned)
					return end;
			}
			return end;
		}

		// `point` turned about `head` to within the angle whose cosine and sine are given of the direction `head` to `target`,
		// at its distance from head.
		glm::vec3 LimitAngle(const glm::vec3& head, const glm::vec3& point, const glm::vec3& target, float cosMax, float sinMax)
		{
			const glm::vec3 offset = point - head, axisOffset = target - head;
			const float length = glm::length(offset), axisLength = glm::length(axisOffset);
			if (length < Epsilon || axisLength < Epsilon)
				return point;
			const glm::vec3 direction = offset / length, axis = axisOffset / axisLength;
			const float cosine = glm::dot(direction, axis);
			if (cosine >= cosMax)
				return point;
			// Toward `direction` from the axis; any side for a point straight behind it.
			const glm::vec3 side = glm::normalize(AcrossIfVanished(direction - axis * cosine, axis));
			return head + (axis * cosMax + side * sinMax) * length;
		}
	}

	void SimulateSpringChain(const SpringSimulationRequest& request, std::span<SpringPoint> points)
	{
		const size_t count = points.size();
		SV_CORE_ASSERT(request.Animated.size() == count + 1 && request.PreviousAnimated.size() == count + 1, "one animated position per joint plus the tip");
		SV_CORE_ASSERT(count <= SpringChain::MaxChainLength, "chains have at most MaxChainLength joints");
		SV_CORE_ASSERT(request.Stiffness >= 0 && request.Stiffness <= SpringChain::MaxStiffness && request.Damping >= 0 && request.Radius >= 0, "settings outside their ranges add energy or overflow");
		SV_CORE_ASSERT(request.MaxAngle >= 0 && request.MaxAngle <= std::numbers::pi_v<float>, "MaxAngle is between 0 and pi");
		SV_CORE_ASSERT(!request.Continuous || !request.World || request.WorldSweep, "a world that points are kept out of must also stop them");
		SV_CORE_ASSERT(!request.WholeBones || !request.World || request.WorldBone, "a world that points are kept out of must also keep the bones out");
		constexpr float longest = static_cast<float>(MaxSpringSteps) / SpringStepRate;
		// The buffers below hold MaxChainLength joints: a longer chain (only C++ callers past the assert) is not
		// simulated.
		if (count == 0 || count > SpringChain::MaxChainLength || request.Animated.size() != count + 1 || request.PreviousAnimated.size() != count + 1 || !(request.Seconds > 0))
			return;
		const float seconds = std::min(request.Seconds, longest);
		// A hitch: the points move along with the first joint for the part of the frame that is not simulated, and the
		// animated pose is interpolated over the simulated rest.
		const float skipped = 1.0f - seconds / request.Seconds;
		std::array<glm::vec3, SpringChain::MaxChainLength + 1> start{};
		for (size_t i = 0; i <= count; i++)
			start[i] = glm::mix(request.PreviousAnimated[i], request.Animated[i], skipped);
		const glm::vec3 carried = start[0] - request.PreviousAnimated[0];
		for (SpringPoint& point : points)
			point.Position += carried;

		const uint32_t steps = std::clamp(static_cast<uint32_t>(std::ceil(seconds * SpringStepRate)), 1u, MaxSpringSteps);
		const float step = seconds / static_cast<float>(steps);
		const float decay = std::exp(-request.Damping * step);
		// Below pi the limit can bind; at pi every direction is inside it.
		const bool limited = request.MaxAngle < std::numbers::pi_v<float>;
		const float cosMax = std::cos(request.MaxAngle), sinMax = std::sin(request.MaxAngle);
		std::array<glm::vec3, SpringChain::MaxChainLength + 1> animated{};
		for (uint32_t substep = 1; substep <= steps; substep++)
		{
			// The animated pose moves evenly through the frame, so a fast-moving character does not jerk its points
			// once per frame.
			const float progress = static_cast<float>(substep) / static_cast<float>(steps);
			for (size_t i = 0; i <= count; i++)
				animated[i] = glm::mix(start[i], request.Animated[i], progress);
			glm::vec3 head = animated[0];
			// Where that was before this substep.
			glm::vec3 previousHead = glm::mix(start[0], request.Animated[0], static_cast<float>(substep - 1) / static_cast<float>(steps));
			// How far the simulated chain so far turned away from the animated one: the animated shape below follows it.
			glm::quat turn(1, 0, 0, 0);
			for (size_t i = 0; i < count; i++)
			{
				SpringPoint& point = points[i];
				const glm::vec3 bone = animated[i + 1] - animated[i];
				const float length = glm::length(bone);
				const glm::vec3 target = head + turn * bone;
				// The velocity is stored (not the previous position, as in Verlet), so substeps of different lengths integrate
				// correctly; updating it before the position (semi-implicit Euler) keeps the stiff pull stable.
				point.Velocity = point.Velocity * decay + (request.Stiffness * (target - point.Position) + request.Acceleration) * step;
				glm::vec3 next = KeepLength(head, point.Position + point.Velocity * step, length, target);
				if (limited)
					next = LimitAngle(head, next, target, cosMax, sinMax);
				for (uint32_t iteration = 0; iteration < SpringConstraintIterations; iteration++)
				{
					bool pushed = false;
					for (const SpringCollisionShape& shape : request.Colliders)
						if (const auto out = PushOut(shape, next, request.Radius, next - head))
						{
							next = *out;
							pushed = true;
						}
					if (request.World)
						if (const auto out = request.World(next))
						{
							next = *out;
							pushed = true;
						}
					if (pushed)
						next = KeepLength(head, next, length, target);
					// Swinging keeps the length, so it comes after.
					if (request.WholeBones)
						if (const auto out = PushBoneOut(request, head, next))
						{
							next = *out;
							pushed = true;
						}
					if (!pushed)
						break;
				}
				// Last: keeping the bone's length can carry a point across what the sweep stopped it at.
				if (request.Continuous && request.WholeBones)
					next = SweepBone(request, previousHead, point.Position, head, next).value_or(next);
				else if (request.Continuous)
					if (const glm::vec3 swept = SweepPoint(request, point.Position, next); glm::length(swept - head) <= length * SpringSweepStretch)
						next = swept;
				// The constraints' corrections become velocity, as in position-based dynamics.
				point.Velocity = (next - point.Position) / step;
				previousHead = std::exchange(point.Position, next);
				const glm::vec3 swung = next - head;
				if (length > Epsilon && glm::length(swung) > Epsilon)
					turn = RotationBetween(bone / length, glm::normalize(swung));
				head = next;
			}
		}
	}

	bool NamesSpringColliders(const SpringChain& chain)
	{
		return std::ranges::any_of(chain.Colliders, [](const SpringChainCollider& named) { return !named.Name.empty(); });
	}

	bool SpringChainNames(const SpringChain& chain, const std::string& name)
	{
		return !name.empty() && std::ranges::find(chain.Colliders, name, &SpringChainCollider::Name) != chain.Colliders.end();
	}

	bool NamesMissingSpringCollider(const SpringChainCollider& named, std::span<const SpringCollider> colliders)
	{
		return !named.Name.empty() && std::ranges::find(colliders, named.Name, &SpringCollider::Name) == colliders.end();
	}

	int32_t FirstChild(const MeshSource& source, uint32_t node)
	{
		const auto found = std::ranges::find(source.Nodes, static_cast<int32_t>(node), &MeshNode::Parent);
		return found == source.Nodes.end() ? -1 : static_cast<int32_t>(found - source.Nodes.begin());
	}

	size_t ChildCount(const MeshSource& source, uint32_t node)
	{
		return static_cast<size_t>(std::ranges::count(source.Nodes, static_cast<int32_t>(node), &MeshNode::Parent));
	}

	std::string ResolveSpringChain(const MeshSource& source, const SpringChain& chain, std::vector<uint32_t>& outJoints)
	{
		outJoints.clear();
		const auto fail = [&](std::string problem) {
			outJoints.clear();
			return problem;
		};
		if (chain.Joint.empty())
			return "Joint is empty";
		const int32_t first = FindNode(source, chain.Joint);
		if (first < 0)
			return fmt::format("joint '{}' not found in '{}'", chain.Joint, source.Key);
		const size_t length = chain.ChainLength == 0 ? SpringChain::MaxChainLength : std::min(chain.ChainLength, SpringChain::MaxChainLength);
		outJoints.push_back(static_cast<uint32_t>(first));
		// The joints, then the tip.
		while (outJoints.size() <= length)
		{
			const int32_t child = FirstChild(source, outJoints.back());
			if (child < 0)
				break;
			outJoints.push_back(static_cast<uint32_t>(child));
		}
		if (outJoints.size() < 2)
			return fail(fmt::format("joint '{}' has no child to swing toward", chain.Joint));
		if (chain.ChainLength != 0 && outJoints.size() <= length)
			return fail(fmt::format("joint '{}' needs {} joints and a tip in a line from it", chain.Joint, length));
		for (uint32_t joint : std::span(outJoints).first(outJoints.size() - 1))
			if (source.Nodes[joint].HasMatrix)
				return fail(fmt::format("joint '{}' has a fixed matrix and cannot be turned", source.Nodes[joint].Name));
		return {};
	}

}
