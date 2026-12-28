#include "Suevite/Physics/StaticPhysicsShapes.h"

#include "Suevite/Animation/PropertyAnimation.h"
#include "Suevite/Asset/AssetManager.h"
#include "Suevite/Core/Hash.h"
#include "Suevite/Math/Math.h"
#include "Suevite/Physics/ColliderShapes.h"
#include "Suevite/Physics/JoltUtils.h"
#include "Suevite/Physics/MeshShapeCache.h"
#include "Suevite/Physics/PhysicsShapeSnapshotImpl.h"
#include "Suevite/Physics/WarningLog.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <Jolt/Geometry/AABox.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Suevite {

	using namespace PhysicsInternal;

	namespace {
		// What a body's shape was built from: everything BuildColliderShape reads, and its layer. Default: nothing yet.
		struct BuiltColliders
		{
			std::optional<BoxColliderComponent> Box;
			std::optional<SphereColliderComponent> Sphere;
			std::optional<CapsuleColliderComponent> Capsule;
			std::optional<MeshColliderComponent> MeshCollider;
			std::optional<std::pair<std::string, uint32_t>> BorrowedMesh;
			// The mesh's asset: a reloaded one cooks a new shape, and one that went away fails to.
			std::weak_ptr<MeshSource> MeshAsset;
			bool HasMeshAsset = false;
			uint64_t MeshHash = 0;
			// The layer's name, and what the project's layers make of it.
			std::string Layer;
			std::optional<uint32_t> LayerIndex;
			glm::vec3 Scale = glm::vec3(1);
		};

		template<typename Component>
		bool Same(const std::optional<Component>& built, const Component* current)
		{
			return current ? built == *current : !built;
		}

		template<typename Component>
		std::optional<Component> Copy(const Component* current)
		{
			return current ? std::optional<Component>(*current) : std::nullopt;
		}

		// What a collider's shape follows from, as numbers: which kind, then sizes and offsets.
		std::vector<float> DescribeColliders(const BuiltColliders& built)
		{
			std::vector<float> values;
			const auto add = [&](std::initializer_list<float> more) { values.insert(values.end(), more); };
			if (built.Box)
				add({ 1.0f, built.Box->HalfExtents.x, built.Box->HalfExtents.y, built.Box->HalfExtents.z, built.Box->Offset.x, built.Box->Offset.y, built.Box->Offset.z });
			if (built.Sphere)
				add({ 2.0f, built.Sphere->Radius, built.Sphere->Offset.x, built.Sphere->Offset.y, built.Sphere->Offset.z });
			if (built.Capsule)
				add({ 3.0f, built.Capsule->Radius, built.Capsule->HalfHeight, built.Capsule->Offset.x, built.Capsule->Offset.y, built.Capsule->Offset.z });
			if (built.MeshCollider)
			{
				const uint32_t index = built.BorrowedMesh ? built.BorrowedMesh->second : built.MeshCollider->MeshIndex;
				add({ 4.0f, static_cast<float>(index), built.MeshCollider->Convex ? 1.0f : 0.0f });
			}
			add({ built.Scale.x, built.Scale.y, built.Scale.z });
			return values;
		}

		class PointCollector final : public JPH::CollidePointCollector
		{
		public:
			void AddHit(const JPH::CollidePointResult&) override
			{
				Hit = true;
				ForceEarlyOut();
			}
			bool Hit = false;
		};
	}

	struct StaticPhysicsShapes::Impl
	{
		Impl(Scene& scene, StaticPhysicsBodies bodies)
			: Owner(scene)
			, Kinds(bodies)
		{
		}

		struct Body
		{
			BuiltColliders Built;
			// Null when no collider could be built, or the transform cannot place one (reported through Warnings).
			JPH::Ref<JPH::Shape> Shape;
			uint32_t Layer = 0;
			// Valid while Shape is set. Its body ID is made up, unique among the bodies: PhysicsShapeSnapshot::PushOut finds the
			// shape it hit by it.
			JPH::TransformedShape Placed;
			JPH::AABox Bounds;
		};

		Scene& Owner;
		StaticPhysicsBodies Kinds;
		PhysicsLayers Layers;
		// By UUID: the order of the registry changes with edits.
		std::map<UUID, Body> Bodies;
		WarningLog Warnings{ "entity", true };
	};

	struct StaticGeometry::Impl
	{
		struct Solid
		{
			JPH::TransformedShape Shape;
			AABB Bounds;
		};

		glm::mat4 Frame = glm::mat4(1.0f);
		std::vector<glm::vec3> Triangles;
		std::vector<Solid> Solids;
		uint64_t Hash = 0;
	};

	StaticGeometry::StaticGeometry()
		: m_Impl(CreateScope<Impl>())
	{
	}

	StaticGeometry::~StaticGeometry() = default;
	StaticGeometry::StaticGeometry(StaticGeometry&&) noexcept = default;
	StaticGeometry& StaticGeometry::operator=(StaticGeometry&&) noexcept = default;

	const std::vector<glm::vec3>& StaticGeometry::GetTriangles() const
	{
		return m_Impl->Triangles;
	}

	size_t StaticGeometry::GetSolidCount() const
	{
		return m_Impl->Solids.size();
	}

	const AABB& StaticGeometry::GetSolidBounds(size_t solid) const
	{
		return m_Impl->Solids[solid].Bounds;
	}

	bool StaticGeometry::SolidContains(size_t solid, const glm::vec3& point) const
	{
		PointCollector collector;
		m_Impl->Solids[solid].Shape.CollidePoint(ToJolt(glm::vec3(m_Impl->Frame * glm::vec4(point, 1.0f))), collector);
		return collector.Hit;
	}

	uint64_t StaticGeometry::GetHash() const
	{
		return m_Impl->Hash;
	}

	bool StaysInPlace(Entity entity, const std::unordered_set<UUID>& animated)
	{
		for (; entity; entity = entity.GetParent())
		{
			const auto* body = entity.TryGetComponent<RigidBodyComponent>();
			const auto* animator = entity.TryGetComponent<AnimatorComponent>();
			if ((body && body->Type == RigidBodyType::Dynamic) || (animator && animator->RootMotion) || entity.HasComponent<ScriptComponent>() || entity.HasComponent<NavAgentComponent>() || entity.HasComponent<CharacterControllerComponent>() || entity.HasComponent<BoneAttachmentComponent>() || animated.contains(entity.GetUUID()))
				return false;
		}
		return true;
	}

	StaticPhysicsShapes::StaticPhysicsShapes(Scene& scene, StaticPhysicsBodies bodies)
		: m_Impl(CreateScope<Impl>(scene, bodies))
	{
		AcquireJolt();
		Refresh();
	}

	StaticPhysicsShapes::~StaticPhysicsShapes()
	{
		// Shapes go first: Jolt's allocator callbacks stay, but its types do not outlive the last user.
		m_Impl.reset();
		ReleaseJolt();
	}

	const PhysicsLayers& StaticPhysicsShapes::GetLayers() const
	{
		return m_Impl->Layers;
	}

	void StaticPhysicsShapes::Refresh()
	{
		Impl& impl = *m_Impl;
		Scene& scene = impl.Owner;
		impl.Layers = scene.ResolvePhysicsLayers();
		std::map<UUID, Impl::Body> bodies;
		const bool still = impl.Kinds == StaticPhysicsBodies::StaticAndStill;
		const std::unordered_set<UUID> animated = still ? PropertyAnimation::CollectTargets(scene) : std::unordered_set<UUID>();
		for (entt::entity handle : scene.GetAllEntitiesWith<RigidBodyComponent>())
		{
			Entity entity(handle, &scene);
			const auto& rigidBody = entity.GetComponent<RigidBodyComponent>();
			// Scripts bake navigation while they tear a level down and build the next.
			if (rigidBody.Type != RigidBodyType::Static && !(still && rigidBody.Type == RigidBodyType::Kinematic && StaysInPlace(entity, animated)))
				continue;
			if (rigidBody.IsTrigger || entity.HasComponent<CharacterControllerComponent>() || scene.IsEntityPendingDestruction(entity))
				continue;
			const auto* box = entity.TryGetComponent<BoxColliderComponent>();
			const auto* sphere = entity.TryGetComponent<SphereColliderComponent>();
			const auto* capsule = entity.TryGetComponent<CapsuleColliderComponent>();
			const auto* mesh = entity.TryGetComponent<MeshColliderComponent>();
			if (!box && !sphere && !capsule && !mesh)
				continue;
			const glm::mat4 world = scene.GetWorldTransform(entity);
			glm::vec3 position, scale;
			glm::quat rotation;
			if (!Math::IsFinite(world) || !Math::DecomposeTransform(world, position, rotation, scale))
			{
				// Kept, so the warning is not repeated, and rebuilt once it can be placed.
				impl.Warnings.Report(entity, { "degenerate transform; the preview leaves its body out" });
				bodies.emplace(entity.GetUUID(), Impl::Body{});
				continue;
			}
			Impl::Body body;
			if (auto found = impl.Bodies.find(entity.GetUUID()); found != impl.Bodies.end())
				body = std::move(found->second);

			std::optional<std::pair<std::string, uint32_t>> borrowed;
			if (const auto* shown = entity.TryGetComponent<MeshComponent>(); mesh && mesh->Mesh.empty() && shown)
				borrowed.emplace(shown->Mesh, shown->MeshIndex);
			const std::string meshKey = borrowed ? borrowed->first : (mesh ? mesh->Mesh : std::string());
			const Ref<MeshSource> asset = meshKey.empty() ? nullptr : AssetManager::GetMesh(meshKey);
			const std::optional<uint32_t> layer = impl.Layers.Find(rigidBody.Layer);
			const BuiltColliders& built = body.Built;
			const bool current = built.Scale == scale && built.Layer == rigidBody.Layer && built.LayerIndex == layer && Same(built.Box, box) && Same(built.Sphere, sphere) && Same(built.Capsule, capsule) && Same(built.MeshCollider, mesh) && built.BorrowedMesh == borrowed && built.HasMeshAsset == (asset != nullptr) && built.MeshAsset.lock() == asset;
			if (!current)
			{
				body.Built = { .Box = Copy(box), .Sphere = Copy(sphere), .Capsule = Copy(capsule), .MeshCollider = Copy(mesh), .BorrowedMesh = borrowed, .MeshAsset = asset, .HasMeshAsset = asset != nullptr, .Layer = rigidBody.Layer, .LayerIndex = layer, .Scale = scale };
				std::vector<std::string> warnings;
				body.Shape = BuildColliderShape(entity, scale, 1.0f, nullptr, false, true, warnings).Shape;
				if (mesh)
					body.Built.MeshHash = GetMeshShapeHash(meshKey, borrowed ? borrowed->second : mesh->MeshIndex, mesh->Convex);
				// An unknown layer plays on Default, as a body's does.
				if (!layer)
					warnings.push_back("unknown physics layer '" + rigidBody.Layer + "', using Default");
				body.Layer = layer.value_or(0);
				impl.Warnings.Report(entity, warnings);
			}
			if (body.Shape)
			{
				const JPH::Quat joltRotation = ToJolt(glm::normalize(rotation));
				// A shape is placed by its center of mass, as a body is.
				body.Placed = JPH::TransformedShape(ToJolt(position) + joltRotation * body.Shape->GetCenterOfMass(), joltRotation, body.Shape, JPH::BodyID(static_cast<JPH::uint32>(bodies.size())));
				body.Bounds = body.Placed.GetWorldSpaceBounds();
			}
			bodies.emplace(entity.GetUUID(), std::move(body));
		}
		for (const auto& [uuid, body] : impl.Bodies)
			if (!bodies.contains(uuid))
				impl.Warnings.Forget(uuid);
		impl.Bodies = std::move(bodies);
	}

	PhysicsShapeSnapshot StaticPhysicsShapes::CollectShapes(const glm::vec3& min, const glm::vec3& max, float radius, const PhysicsQueryFilter& filter, const std::function<bool(UUID)>& accept) const
	{
		if (!IsValidShapeRegion(min, max, radius))
			return {};
		const JPH::AABox region(ToJolt(min), ToJolt(max));
		const glm::vec3 center = (min + max) * 0.5f;
		std::vector<PhysicsShapeSnapshot::Candidate> candidates;
		for (const auto& [uuid, body] : m_Impl->Bodies)
		{
			if (!body.Shape || (filter.LayerMask & (1u << body.Layer)) == 0 || uuid == filter.IgnoreEntity || !body.Bounds.Overlaps(region) || (accept && !accept(uuid)))
				continue;
			candidates.push_back(PhysicsShapeSnapshot::Candidate::At(uuid, body.Placed, center));
		}
		return PhysicsShapeSnapshot::FromCandidates(std::move(candidates), radius);
	}

	std::vector<RaycastHit> StaticPhysicsShapes::RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const PhysicsQueryFilter& filter) const
	{
		const auto unitDirection = CastDirection(direction, maxDistance);
		if (!unitDirection || !IsFiniteVec(origin))
			return {};
		const JPH::RRayCast ray(ToJolt(origin), ToJolt(*unitDirection * maxDistance));
		const JPH::AABox swept(ToJolt(glm::min(origin, origin + *unitDirection * maxDistance)), ToJolt(glm::max(origin, origin + *unitDirection * maxDistance)));
		std::vector<RaycastHit> hits;
		for (const auto& [uuid, body] : m_Impl->Bodies)
		{
			if (!body.Shape || (filter.LayerMask & (1u << body.Layer)) == 0 || uuid == filter.IgnoreEntity || !body.Bounds.Overlaps(swept))
				continue;
			JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
			body.Placed.CastRay(ray, JPH::RayCastSettings(), collector);
			for (const JPH::RayCastResult& result : collector.mHits)
			{
				RaycastHit& hit = hits.emplace_back();
				hit.EntityID = uuid;
				hit.Distance = result.mFraction * maxDistance;
				hit.Point = origin + *unitDirection * hit.Distance;
				hit.Normal = FromJolt(body.Placed.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, ToJolt(hit.Point)));
			}
		}
		return SortHits(std::move(hits));
	}

	StaticGeometry StaticPhysicsShapes::CollectGeometry(const glm::mat4& frame, const glm::vec3& halfSize, uint32_t layerMask, bool triangles) const
	{
		StaticGeometry geometry;
		StaticGeometry::Impl& out = *geometry.m_Impl;
		out.Frame = frame;
		const glm::mat4 toFrame = glm::inverse(frame);
		const AABB box{ -halfSize, halfSize };
		const AABB worldBox = box.Transformed(frame);
		const JPH::AABox region(ToJolt(worldBox.Min), ToJolt(worldBox.Max));
		std::vector<int32_t> hashed;
		for (const auto& [uuid, body] : m_Impl->Bodies)
		{
			if (!body.Shape || (layerMask & (1u << body.Layer)) == 0 || !body.Bounds.Overlaps(region))
				continue;
			const JPH::AABox& bounds = body.Bounds;
			if (!AABB{ FromJolt(bounds.mMin), FromJolt(bounds.mMax) }.Transformed(toFrame).Intersects(box))
				continue;
			// Coarse steps, which rounding in the last bit practically never crosses.
			const auto hash = [&](float value, float steps) { hashed.push_back(static_cast<int32_t>(std::lround(std::clamp(value * steps, -2.0e9f, 2.0e9f)))); };
			for (const float value : DescribeColliders(body.Built))
				hash(value, 256.0f);
			// Not the mesh's name, which a move changes.
			if (body.Built.MeshCollider)
				for (const int shift : { 0, 32 })
					hashed.push_back(static_cast<int32_t>(static_cast<uint32_t>(body.Built.MeshHash >> shift)));
			const JPH::RMat44 placed = body.Placed.GetWorldTransform();
			const glm::mat4 local = toFrame * glm::mat4(glm::vec4(FromJolt(placed.GetAxisX()), 0.0f), glm::vec4(FromJolt(placed.GetAxisY()), 0.0f), glm::vec4(FromJolt(placed.GetAxisZ()), 0.0f), glm::vec4(FromJolt(placed.GetTranslation()), 1.0f));
			for (glm::length_t axis = 0; axis < 3; axis++)
				for (glm::length_t row = 0; row < 3; row++)
				{
					hash(local[axis][row], 256.0f);
					if (axis == 0)
						hash(local[3][row], 64.0f);
				}
			if (!triangles)
				continue;

			// The parts of a compound shape, which has no triangles of its own.
			JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> parts;
			body.Placed.CollectTransformedShapes(region, parts);
			for (const JPH::TransformedShape& part : parts.mHits)
			{
				if (part.mShape->GetType() == JPH::EShapeType::Convex)
				{
					const JPH::AABox partBounds = part.GetWorldSpaceBounds();
					out.Solids.push_back({ part, AABB{ FromJolt(partBounds.mMin), FromJolt(partBounds.mMax) }.Transformed(toFrame) });
				}
				constexpr int Batch = 256;
				std::array<JPH::Float3, size_t{ Batch } * 3> corners;
				JPH::Shape::GetTrianglesContext context;
				part.GetTrianglesStart(context, region, JPH::RVec3::sZero());
				while (const int count = part.GetTrianglesNext(context, Batch, corners.data()))
					for (int corner = 0; corner < count * 3; corner++)
					{
						const JPH::Float3& point = corners[static_cast<size_t>(corner)];
						out.Triangles.emplace_back(toFrame * glm::vec4(point.x, point.y, point.z, 1.0f));
					}
			}
		}
		out.Hash = HashBytes64(hashed.data(), hashed.size() * sizeof(int32_t));
		return geometry;
	}

}
