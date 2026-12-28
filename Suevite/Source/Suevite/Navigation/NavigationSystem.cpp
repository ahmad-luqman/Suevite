#include "Suevite/Navigation/NavigationSystem.h"

#include "Suevite/Core/Log.h"
#include "Suevite/Core/Profiler.h"
#include "Suevite/Math/Math.h"
#include "Suevite/Navigation/NavMeshBaker.h"
#include "Suevite/Network/NetworkSystem.h"
#include "Suevite/Physics/PhysicsWorld.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <DetourCrowd.h>
#include <glm/gtc/constants.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <memory>
#include <utility>

namespace Suevite {

	namespace {

		// The longest step the crowd takes at once, in seconds, and how many of them one update makes up for.
		constexpr float MaxStep = 0.05f;
		constexpr float MaxSteps = 10.0f;
		// How long an agent waits before it looks again for a mesh under it or at its destination, in seconds.
		constexpr float RetryDelay = 0.5f;
		// A destination that moved less than this is followed without a new search, in meters.
		constexpr float FollowDistance = 1.0f;
		// Nearer than this is arrived, whatever StoppingDistance says: the last bit of the way takes forever.
		constexpr float MinStoppingDistance = 0.05f;
		// In radii: nearer than this to the end of its way an agent goes straight for it, and has ended when it comes no closer by
		// MinProgress meters in StallDelay seconds.
		constexpr float NearEnd = 2.0f;
		constexpr float MinProgress = 0.02f;
		constexpr float StallDelay = 0.75f;

		glm::vec3 ToVec3(const float* values)
		{
			return { values[0], values[1], values[2] };
		}

		float LevelDistance(const glm::vec3& a, const glm::vec3& b)
		{
			return glm::length(glm::vec2(a.x - b.x, a.z - b.z));
		}

		// Whether another agent comes close if it goes on and this one takes its way. Only then is planning around others worth
		// it: Detour then keeps clear of walls as well, and agents would creep through doors.
		bool MeetsOthers(dtCrowd& crowd, const dtCrowdAgent& agent)
		{
			constexpr float Horizon = 2.5f;
			for (int i = 0; i < agent.nneis; i++)
			{
				const dtCrowdAgent& other = *crowd.getAgent(agent.neis[i].idx);
				const glm::vec2 offset(other.npos[0] - agent.npos[0], other.npos[2] - agent.npos[2]);
				// The wanted velocity, which avoiding does not change.
				const glm::vec2 velocity(other.vel[0] - agent.dvel[0], other.vel[2] - agent.dvel[2]);
				const float speed = glm::dot(velocity, velocity);
				const float time = speed > 1e-6f ? std::clamp(-glm::dot(offset, velocity) / speed, 0.0f, Horizon) : 0.0f;
				if (other.active && glm::length(offset + velocity * time) < (agent.params.radius + other.params.radius) * 1.5f)
					return true;
			}
			return false;
		}

		dtCrowdAgentParams GetParams(const NavAgentComponent& component)
		{
			dtCrowdAgentParams params{};
			params.radius = component.Radius;
			params.height = component.Height;
			params.maxAcceleration = component.Acceleration;
			params.maxSpeed = component.Speed;
			params.collisionQueryRange = component.Radius * 12.0f;
			params.pathOptimizationRange = component.Radius * 30.0f;
			params.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
			if (component.Avoidance != NavAvoidance::Off)
			{
				params.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE;
				params.obstacleAvoidanceType = static_cast<unsigned char>(static_cast<int>(component.Avoidance) - 1);
			}
			return params;
		}

	}

	struct NavigationSystem::Crowd
	{
		UUID Mesh = 0;
		Ref<NavMeshSurface> Surface;
		glm::mat4 ToWorld = glm::mat4(1.0f);
		glm::mat4 ToMesh = glm::mat4(1.0f);
		std::unique_ptr<dtCrowd, void (*)(dtCrowd*)> Detour{ dtAllocCrowd(), dtFreeCrowd };
		// By slot, null where no agent is.
		std::vector<Agent*> Agents = std::vector<Agent*>(static_cast<size_t>(MaxAgents), nullptr);
		bool WarnedFull = false;
	};

	struct NavigationSystem::Agent
	{
		NavAgentState State = NavAgentState::Idle;
		std::optional<glm::vec3> Destination;
		// The destination on the mesh, in its space, once there is a way or a search for one.
		std::optional<NavMeshSurface::Point> Target;
		// What Target was found for.
		glm::vec3 Requested = glm::vec3(0.0f);
		glm::vec3 Velocity = glm::vec3(0.0f);
		// Where it stood when the update began, in the mesh's space.
		glm::vec3 Start = glm::vec3(0.0f);
		// The entity's place in the world when it did.
		glm::vec3 ArrivedAt = glm::vec3(0.0f);
		// Null while it is on no mesh.
		Crowd* On = nullptr;
		int Slot = -1;
		float RetryIn = 0.0f;
		// The nearest it came to the end of its way, and how long ago.
		float Nearest = std::numeric_limits<float>::max();
		float StalledFor = 0.0f;
		float StoppingDistance = 0.0f;
		float Radius = 0.0f;
		// The entity's velocity or place is ours: what Halt ends.
		bool Driving = false;
		bool WarnedBody = false;
		bool Seen = false;

		dtCrowdAgent* GetDetour() const { return On ? On->Detour->getEditableAgent(Slot) : nullptr; }
	};

	std::string ValidateNavAgent(const NavAgentComponent& component)
	{
		using Limits = NavAgentComponent;
		const auto within = [](const char* field, float value, float low, float high) {
			// Written so that what is not a number fails too.
			return value >= low && value <= high ? std::string() : fmt::format("{} must be {} to {} (got {})", field, low, high, value);
		};
		for (std::string problem : { within("Speed", component.Speed, 0.0f, Limits::MaxSpeed), within("Acceleration", component.Acceleration, 0.0f, Limits::MaxAcceleration), within("TurnSpeed", component.TurnSpeed, 0.0f, Limits::MaxTurnSpeed), within("StoppingDistance", component.StoppingDistance, 0.0f, Limits::MaxStoppingDistance), within("Radius", component.Radius, 0.01f, NavMeshComponent::MaxAgentRadius), within("Height", component.Height, 0.01f, NavMeshComponent::MaxAgentHeight), within("BaseOffset", component.BaseOffset, -Limits::MaxBaseOffset, Limits::MaxBaseOffset) })
			if (!problem.empty())
				return problem;
		return {};
	}

	const char* GetNavAgentStateName(NavAgentState state)
	{
		static constexpr const char* const Names[] = { "Idle", "Moving", "Arrived", "Blocked" };
		static_assert(std::size(Names) == static_cast<size_t>(NavAgentState::Blocked) + 1);
		return Names[static_cast<size_t>(state)];
	}

	NavigationSystem::NavigationSystem(Scene& scene)
		: m_Scene(scene)
	{
		m_Scene.GetRegistry().on_destroy<NavAgentComponent>().connect<&NavigationSystem::OnAgentDestroy>(*this);
		m_Scene.GetRegistry().on_destroy<NavMeshComponent>().connect<&NavigationSystem::OnMeshDestroy>(*this);
	}

	NavigationSystem::~NavigationSystem()
	{
		m_Scene.GetRegistry().on_destroy<NavAgentComponent>().disconnect<&NavigationSystem::OnAgentDestroy>(*this);
		m_Scene.GetRegistry().on_destroy<NavMeshComponent>().disconnect<&NavigationSystem::OnMeshDestroy>(*this);
	}

	// At once rather than in the next update: a reloaded scene has the same UUIDs by then.
	void NavigationSystem::OnAgentDestroy(entt::registry& registry, entt::entity handle)
	{
		const auto* id = registry.try_get<IDComponent>(handle);
		const auto found = id ? m_Agents.find(id->ID) : m_Agents.end();
		if (found == m_Agents.end())
			return;
		Halt(Entity(handle, &m_Scene), *found->second);
		Remove(*found->second);
		m_Agents.erase(found);
	}

	void NavigationSystem::OnMeshDestroy(entt::registry& registry, entt::entity handle)
	{
		if (const auto* id = registry.try_get<IDComponent>(handle))
			m_Meshes.ClearMesh(id->ID);
	}

	NavigationSystem::Agent& NavigationSystem::GetAgent(Entity entity)
	{
		Scope<Agent>& agent = m_Agents[entity.GetUUID()];
		if (!agent)
			agent = CreateScope<Agent>();
		return *agent;
	}

	NavigationSystem::Crowd* NavigationSystem::FindCrowd(UUID mesh)
	{
		const auto found = std::ranges::find_if(m_Crowds, [&](const Scope<Crowd>& crowd) { return crowd->Mesh == mesh; });
		return found != m_Crowds.end() ? found->get() : nullptr;
	}

	void NavigationSystem::RefreshCrowds()
	{
		m_Meshes.Refresh(m_Scene);
		std::erase_if(m_Crowds, [&](const Scope<Crowd>& crowd) {
			const auto mesh = std::ranges::find(m_Meshes.GetMeshes(), crowd->Mesh, &NavMeshSet::Mesh::Entity);
			if (mesh != m_Meshes.GetMeshes().end() && mesh->Surface == crowd->Surface)
			{
				crowd->ToWorld = mesh->ToWorld;
				crowd->ToMesh = mesh->ToMesh;
				return false;
			}
			for (Agent* agent : crowd->Agents)
				if (agent)
					Remove(*agent);
			return true;
		});
	}

	void NavigationSystem::Remove(Agent& agent)
	{
		if (agent.On)
		{
			agent.On->Detour->removeAgent(agent.Slot);
			agent.On->Agents[static_cast<size_t>(agent.Slot)] = nullptr;
		}
		agent.On = nullptr;
		agent.Slot = -1;
		agent.Target.reset();
		agent.RetryIn = 0.0f;
	}

	bool NavigationSystem::Place(Entity entity, Agent& agent, const glm::vec3& feet)
	{
		const auto& component = entity.GetComponent<NavAgentComponent>();
		// Its feet are on the ground, give or take a step or a jump.
		const auto place = m_Meshes.FindNearest(feet, component.Radius + component.Height, component.Radius);
		if (!place)
			return false;
		Crowd* crowd = FindCrowd(place->On->Entity);
		if (!crowd)
		{
			auto created = CreateScope<Crowd>();
			created->Mesh = place->On->Entity;
			created->Surface = place->On->Surface;
			created->ToWorld = place->On->ToWorld;
			created->ToMesh = place->On->ToMesh;
			// The radius only sizes the grid that finds neighbors, and Detour's own searches.
			const float radius = std::max(created->Surface->GetData()->Agent.AgentRadius, 0.5f);
			if (!created->Detour || !created->Detour->init(MaxAgents, radius, created->Surface->GetDetourMesh()))
			{
				SV_CORE_ERROR("Navigation: out of memory for the agents of a mesh");
				return false;
			}
			struct Quality
			{
				float VelocityBias;
				unsigned char Divisions, Rings, Depth;
			};
			constexpr Quality Qualities[] = { { 0.5f, 5, 2, 1 }, { 0.5f, 5, 2, 2 }, { 0.5f, 7, 3, 3 } };
			for (int i = 0; i < static_cast<int>(std::size(Qualities)); i++)
			{
				dtObstacleAvoidanceParams params = *created->Detour->getObstacleAvoidanceParams(i);
				params.velBias = Qualities[i].VelocityBias;
				params.adaptiveDivs = Qualities[i].Divisions;
				params.adaptiveRings = Qualities[i].Rings;
				params.adaptiveDepth = Qualities[i].Depth;
				created->Detour->setObstacleAvoidanceParams(i, &params);
			}
			crowd = m_Crowds.emplace_back(std::move(created)).get();
		}
		const dtCrowdAgentParams params = GetParams(component);
		const int slot = crowd->Detour->addAgent(&place->Point.Position.x, &params);
		if (slot < 0)
		{
			if (!std::exchange(crowd->WarnedFull, true))
				SV_CORE_WARN("Navigation: a mesh carries at most {} agents; '{}' and later ones stay where they are", MaxAgents, entity.GetName());
			return false;
		}
		if (crowd->Detour->getAgent(slot)->state != DT_CROWDAGENT_STATE_WALKING)
		{
			crowd->Detour->removeAgent(slot);
			return false;
		}
		agent.On = crowd;
		agent.Slot = slot;
		agent.Target.reset();
		crowd->Agents[static_cast<size_t>(slot)] = &agent;
		return true;
	}

	void NavigationSystem::RequestDestination(Agent& agent)
	{
		dtCrowdAgent& detour = *agent.GetDetour();
		if (!agent.Destination)
		{
			if (agent.Target)
				agent.On->Detour->resetMoveTarget(agent.Slot);
			agent.Target.reset();
			return;
		}
		const glm::vec3 wanted = glm::vec3(agent.On->ToMesh * glm::vec4(*agent.Destination, 1.0f));
		if (agent.Target && agent.Requested == wanted)
			return;
		// A search that is under way finishes first, or a destination that never rests would never be found.
		if (agent.Target && (detour.targetState == DT_CROWDAGENT_TARGET_REQUESTING || detour.targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE || detour.targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH))
			return;
		if (!agent.Target && agent.RetryIn > 0.0f)
			return;
		const auto target = agent.On->Surface->FindNearest(wanted, NavMeshSet::DefaultReach);
		if (!target)
		{
			agent.On->Detour->resetMoveTarget(agent.Slot);
			agent.Target.reset();
			agent.RetryIn = RetryDelay;
			return;
		}
		const bool near = agent.Target && detour.targetState == DT_CROWDAGENT_TARGET_VALID && !detour.partial && glm::distance(agent.Target->Position, target->Position) < FollowDistance;
		agent.Requested = wanted;
		agent.Target = target;
		agent.Nearest = std::numeric_limits<float>::max();
		agent.StalledFor = 0.0f;
		if (near)
		{
			// Sliding the end of the way along the ground, which walls can stop.
			detour.corridor.moveTargetPosition(&target->Position.x, agent.On->Surface->GetDetourQuery(), agent.On->Detour->getFilter(0));
			if (LevelDistance(ToVec3(detour.corridor.getTarget()), target->Position) < 0.01f && detour.corridor.getLastPoly() == target->Polygon)
			{
				detour.targetRef = target->Polygon;
				std::copy_n(&target->Position.x, 3, detour.targetPos);
				return;
			}
		}
		agent.On->Detour->requestMoveTarget(agent.Slot, target->Polygon, &target->Position.x);
	}

	void NavigationSystem::UpdateState(Agent& agent, float deltaTime)
	{
		if (!agent.Destination || agent.State == NavAgentState::Arrived)
			return;
		if (!agent.On || !agent.Target)
		{
			agent.State = NavAgentState::Blocked;
			return;
		}
		const dtCrowdAgent& detour = *agent.GetDetour();
		if (detour.targetState == DT_CROWDAGENT_TARGET_FAILED)
		{
			agent.State = NavAgentState::Blocked;
			return;
		}
		const glm::vec3 position = ToVec3(detour.npos);
		const float reach = std::max(agent.StoppingDistance, MinStoppingDistance);
		if (detour.targetState == DT_CROWDAGENT_TARGET_VALID)
		{
			const glm::vec3 end = ToVec3(detour.corridor.getTarget());
			const NavAgentState ended = detour.partial ? NavAgentState::Blocked : NavAgentState::Arrived;
			const float distance = LevelDistance(position, end);
			const bool level = std::abs(position.y - end.y) <= detour.params.height;
			if (distance < agent.Nearest - MinProgress)
			{
				agent.Nearest = distance;
				agent.StalledFor = 0.0f;
			}
			else
				agent.StalledFor += deltaTime;
			// Beside it and not getting closer: something stands there, or its body is wider than the mesh was made for.
			if (level && (distance <= reach || (distance <= detour.params.radius * NearEnd && agent.StalledFor > StallDelay)))
			{
				agent.State = ended;
				return;
			}
			// Agents sent to one place gather around those who got there.
			for (int i = 0; i < detour.nneis; i++)
			{
				const Agent* neighbor = agent.On->Agents[static_cast<size_t>(detour.neis[i].idx)];
				if (!neighbor || neighbor->State != ended || !neighbor->Destination)
					continue;
				const float touching = agent.Radius + neighbor->Radius;
				// Avoidance keeps some of them at a distance: they settle once they get no closer.
				const float near = agent.StalledFor > StallDelay ? touching * 1.5f : touching * 1.1f;
				if (glm::distance(*neighbor->Destination, *agent.Destination) < touching && LevelDistance(position, ToVec3(neighbor->GetDetour()->npos)) < near + reach)
				{
					agent.State = ended;
					return;
				}
			}
			// Back on its way once it is clear of where it was stuck.
			if (agent.State == NavAgentState::Blocked && detour.partial && distance <= detour.params.radius * NearEnd * 1.5f)
				return;
		}
		agent.State = NavAgentState::Moving;
	}

	void NavigationSystem::Halt(Entity entity, Agent& agent)
	{
		agent.Velocity = glm::vec3(0.0f);
		// Once: a player or a script may move it from here on.
		if (std::exchange(agent.Driving, false) && entity && m_Scene.GetPhysicsWorld()->HasCharacter(entity))
			m_Scene.GetPhysicsWorld()->MoveCharacter(entity, glm::vec3(0.0f));
	}

	void NavigationSystem::Apply(Entity entity, Agent& agent, float deltaTime)
	{
		const auto& component = entity.GetComponent<NavAgentComponent>();
		PhysicsWorld& physics = *m_Scene.GetPhysicsWorld();
		const dtCrowdAgent& detour = *agent.GetDetour();
		const glm::mat3 axes(agent.On->ToWorld);
		const glm::vec3 position = ToVec3(detour.npos);
		// Not the crowd's velocity: this holds what kept agents apart and on the mesh too.
		glm::vec3 velocity = axes * ((position - agent.Start) / deltaTime);
		if (const float speed = glm::length(velocity), limit = component.Speed * 2.0f; speed > limit)
			velocity *= limit / speed;
		agent.Velocity = velocity;
		agent.Driving = true;

		const glm::mat4 world = m_Scene.GetWorldTransform(entity);
		glm::vec3 place, scale;
		glm::quat rotation;
		Math::DecomposeTransform(world, place, rotation, scale);
		const Entity parent = entity.GetParent();
		if (component.TurnSpeed > 0.0f)
		{
			const glm::vec3 heading = axes * ToVec3(detour.vel);
			const glm::vec3 forward = rotation * glm::vec3(0.0f, 0.0f, -1.0f);
			// Slower than this, the direction is mostly noise.
			if (glm::length(glm::vec2(heading.x, heading.z)) > std::max(component.Speed * 0.05f, 0.01f))
			{
				constexpr float Turn = glm::two_pi<float>();
				float angle = Math::Atan2(-heading.x, -heading.z) - Math::Atan2(-forward.x, -forward.z);
				angle -= std::round(angle / Turn) * Turn;
				const float limit = glm::radians(component.TurnSpeed) * deltaTime;
				rotation = glm::normalize(Math::YawRotation(std::clamp(angle, -limit, limit)) * rotation);
				glm::quat parentRotation(1.0f, 0.0f, 0.0f, 0.0f);
				if (parent)
				{
					glm::vec3 parentPlace, parentScale;
					Math::DecomposeTransform(m_Scene.GetWorldTransform(parent), parentPlace, parentRotation, parentScale);
				}
				entity.GetTransform().Rotation = glm::normalize(glm::inverse(parentRotation) * rotation);
			}
		}
		if (physics.HasCharacter(entity))
		{
			// Gravity and the ground decide the height.
			physics.MoveCharacter(entity, glm::vec3(velocity.x, 0.0f, velocity.z));
			return;
		}
		const glm::vec3 origin = glm::vec3(agent.On->ToWorld * glm::vec4(position + glm::vec3(0.0f, component.BaseOffset, 0.0f), 1.0f));
		entity.GetTransform().Translation = parent ? glm::vec3(glm::inverse(m_Scene.GetWorldTransform(parent)) * glm::vec4(origin, 1.0f)) : origin;
	}

	void NavigationSystem::Update(float deltaTime)
	{
		SV_PROFILE_SCOPE("Navigation");
		const auto view = m_Scene.GetAllEntitiesWith<NavAgentComponent>();
		// A stopped clock moves nobody.
		if (!(deltaTime > 0.0f) || (m_Agents.empty() && view.begin() == view.end()))
			return;
		RefreshCrowds();

		PhysicsWorld& physics = *m_Scene.GetPhysicsWorld();
		const NetworkSystem* network = m_Scene.GetNetworkSystem();
		std::map<UUID, Entity> entities;
		for (const auto handle : view)
			if (const Entity entity(handle, &m_Scene); entity.GetComponent<NavAgentComponent>().Enabled && !m_Scene.IsEntityPendingDestruction(entity))
				entities.emplace(entity.GetUUID(), entity);
		std::erase_if(m_Agents, [&](auto& entry) {
			if (entities.contains(entry.first))
				return false;
			const Entity entity = m_Scene.GetEntityByUUID(entry.first);
			Halt(entity, *entry.second);
			Remove(*entry.second);
			// A disabled one keeps where it was going.
			return !entity || !entity.HasComponent<NavAgentComponent>() || !entry.second->Destination;
		});

		// Agents that others decide, here or on another machine, are only in the way.
		std::vector<std::pair<Entity, Agent*>> moving;
		for (const auto& [uuid, entity] : entities)
		{
			Agent& agent = GetAgent(entity);
			const auto& component = entity.GetComponent<NavAgentComponent>();
			agent.StoppingDistance = component.StoppingDistance;
			agent.Radius = component.Radius;
			agent.RetryIn = std::max(agent.RetryIn - deltaTime, 0.0f);
			const bool character = physics.HasCharacter(entity);
			const auto* body = entity.TryGetComponent<RigidBodyComponent>();
			const bool physical = body && !character && body->Type != RigidBodyType::Kinematic;
			if (physical && agent.Destination && !std::exchange(agent.WarnedBody, true))
				SV_CORE_WARN("Navigation: '{}' cannot walk with a RigidBody that is not Kinematic; use that Type, or a CharacterController", entity.GetName());
			const bool drives = !physical && !physics.RagdollOwnsRoot(entity) && (!network || network->HasAuthority(entity));

			const glm::vec3 origin(m_Scene.GetWorldTransform(entity)[3]);
			if (!Math::IsFinite(origin))
			{
				Halt(entity, agent);
				Remove(agent);
				agent.State = agent.Destination ? NavAgentState::Blocked : NavAgentState::Idle;
				continue;
			}
			const auto feetOn = [&](const glm::mat4& toWorld) { return origin - glm::vec3(toWorld[1]) * component.BaseOffset; };
			if (agent.On)
			{
				// Where it really is: physics, a script or a push may have had other plans. Far off, it starts anew.
				dtCrowdAgent& detour = *agent.GetDetour();
				const glm::vec3 feet = glm::vec3(agent.On->ToMesh * glm::vec4(feetOn(agent.On->ToWorld), 1.0f));
				const glm::vec3 before = ToVec3(detour.npos);
				if (detour.state != DT_CROWDAGENT_STATE_WALKING || LevelDistance(feet, before) > std::max(component.Radius * 2.0f, component.Speed * deltaTime * 2.0f) || std::abs(feet.y - before.y) > component.Height)
					Remove(agent);
				else
				{
					// Others foresee where it goes only if they know how fast it is. Detour goes on with the last wanted velocity of an
					// agent without a target, so its own place says nothing about that.
					if (!agent.Driving)
					{
						const glm::vec3 velocity = (feet - agent.Start) / deltaTime;
						std::copy_n(&velocity.x, 3, detour.vel);
						std::copy_n(&velocity.x, 3, detour.dvel);
					}
					detour.npos[0] = feet.x;
					detour.npos[2] = feet.z;
				}
			}
			if (!agent.On && agent.RetryIn <= 0.0f && !Place(entity, agent, feetOn(glm::mat4(1.0f))))
				agent.RetryIn = RetryDelay;
			if (agent.On)
			{
				dtCrowdAgentParams params = GetParams(component);
				// Near its end, planning would keep it from a place beside walls and others. What keeps agents apart still does.
				const dtCrowdAgent& detour = *agent.GetDetour();
				const bool nearEnd = agent.Target && detour.targetState == DT_CROWDAGENT_TARGET_VALID && LevelDistance(ToVec3(detour.npos), ToVec3(detour.corridor.getTarget())) < component.Radius * NearEnd;
				if (nearEnd || !agent.Target || !MeetsOthers(*agent.On->Detour, detour))
					params.updateFlags &= static_cast<unsigned char>(~DT_CROWD_OBSTACLE_AVOIDANCE);
				agent.On->Detour->updateAgentParameters(agent.Slot, &params);
				agent.Start = ToVec3(agent.GetDetour()->npos);
				if (!drives && agent.Target)
				{
					agent.On->Detour->resetMoveTarget(agent.Slot);
					agent.Target.reset();
				}
				if (drives && agent.State != NavAgentState::Arrived)
					RequestDestination(agent);
			}
			if (drives && agent.Destination)
				moving.emplace_back(entity, &agent);
			else
				Halt(entity, agent);
		}

		const auto steps = static_cast<int>(std::ceil(std::min(deltaTime / MaxStep, MaxSteps) - 1e-3f));
		for (const Scope<Crowd>& crowd : m_Crowds)
			for (int step = 0; step < std::max(steps, 1); step++)
				crowd->Detour->update(deltaTime / static_cast<float>(std::max(steps, 1)), nullptr);

		for (auto& [entity, agent] : moving)
		{
			UpdateState(*agent, deltaTime);
			if (agent->State == NavAgentState::Moving)
				Apply(entity, *agent, deltaTime);
			else
			{
				Halt(entity, *agent);
				if (agent->State == NavAgentState::Arrived && agent->Target)
				{
					agent->ArrivedAt = glm::vec3(m_Scene.GetWorldTransform(entity)[3]);
					agent->On->Detour->resetMoveTarget(agent->Slot);
					agent->Target.reset();
				}
			}
		}
	}

	void NavigationSystem::SetDestination(Entity entity, const glm::vec3& destination)
	{
		Agent& agent = GetAgent(entity);
		if (agent.State == NavAgentState::Arrived)
		{
			const auto& component = entity.GetComponent<NavAgentComponent>();
			const glm::vec3 origin(m_Scene.GetWorldTransform(entity)[3]);
			const glm::vec3 feet = origin - glm::vec3(0.0f, component.BaseOffset, 0.0f);
			const bool reached = LevelDistance(feet, destination) <= std::max(component.StoppingDistance, MinStoppingDistance) && std::abs(feet.y - destination.y) <= component.Height;
			const bool same = agent.Destination == destination && glm::distance(origin, agent.ArrivedAt) <= component.Radius;
			if (reached || same)
			{
				agent.Destination = destination;
				return;
			}
		}
		// An agent that is blocked stays so until it finds a way.
		if (agent.State != NavAgentState::Blocked || !agent.Destination)
			agent.State = NavAgentState::Moving;
		// A place without a mesh is worth asking for again only now and then, unless it is another one.
		if (!agent.Destination || glm::distance(*agent.Destination, destination) > FollowDistance)
			agent.RetryIn = 0.0f;
		agent.Destination = destination;
	}

	void NavigationSystem::Stop(Entity entity)
	{
		const auto found = m_Agents.find(entity.GetUUID());
		if (found == m_Agents.end())
			return;
		found->second->Destination.reset();
		found->second->State = NavAgentState::Idle;
		Halt(entity, *found->second);
	}

	NavigationSystem::Status NavigationSystem::GetStatus(Entity entity) const
	{
		Status status;
		const auto found = m_Agents.find(entity.GetUUID());
		if (found == m_Agents.end())
			return status;
		const Agent& agent = *found->second;
		status.State = agent.State;
		status.Destination = agent.Destination;
		status.Velocity = agent.Velocity;
		if (agent.State != NavAgentState::Moving || !agent.On || !agent.Target)
			return status;
		const dtPathCorridor& corridor = agent.GetDetour()->corridor;
		if (corridor.getPathCount() == 0)
			return status;
		status.Path = agent.On->Surface->FindCorners(ToVec3(corridor.getPos()), ToVec3(corridor.getTarget()), corridor.getPath(), corridor.getPathCount());
		for (glm::vec3& point : status.Path)
			point = glm::vec3(agent.On->ToWorld * glm::vec4(point, 1.0f));
		status.RemainingDistance = GetPathLength(status.Path);
		return status;
	}

	const NavMeshSet& NavigationSystem::GetMeshes()
	{
		RefreshCrowds();
		return m_Meshes;
	}

	bool NavigationSystem::Bake(Entity entity, std::string& outError)
	{
		Ref<const NavMeshData> mesh = BakeNavMesh(m_Scene, entity, outError);
		if (!mesh)
			return false;
		m_Meshes.SetMesh(entity.GetUUID(), std::move(mesh));
		return true;
	}

	void NavigationSystem::DrawDebug()
	{
		for (const NavMeshSet::Mesh& mesh : GetMeshes().GetMeshes())
			DrawNavMesh(*mesh.Surface->GetData(), mesh.ToWorld);
		for (const auto& [uuid, agent] : m_Agents)
			if (const Entity entity = m_Scene.GetEntityByUUID(uuid); entity && agent->State == NavAgentState::Moving)
				DrawNavPath(m_Meshes, GetStatus(entity).Path);
	}

}
