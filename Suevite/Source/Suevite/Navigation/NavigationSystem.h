#pragma once

#include "Suevite/Navigation/NavMeshSet.h"

#include "Suevite/Core/Base.h"
#include "Suevite/Core/UUID.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Suevite {

	class Entity;
	class Scene;
	struct NavAgentComponent;

	// Checks a NavAgent's ranges: the problem, naming the field, or empty.
	std::string ValidateNavAgent(const NavAgentComponent& component);

	enum class NavAgentState
	{
		// Has no destination.
		Idle = 0,
		Moving,
		// Within StoppingDistance of its destination, or stopped by agents that arrived there first.
		Arrived,
		// No mesh reaches it or its destination, or there is no way there: it went as near as it could. It goes on by itself when
		// a way opens.
		Blocked
	};
	const char* GetNavAgentStateName(NavAgentState state);

	// Moves the NavAgents of a running scene with Detour's crowds, one for each navigation mesh. Runs after scripts and before
	// animation and physics: an agent with a CharacterController sets the velocity the next fixed steps walk with, and starts
	// each update from where physics left it. Everything happens in the order of UUIDs. Main thread only.
	class NavigationSystem
	{
	public:
		// On one mesh; further agents stay Blocked.
		static constexpr int MaxAgents = 1024;

		struct Status
		{
			NavAgentState State = NavAgentState::Idle;
			std::optional<glm::vec3> Destination;
			// In world space, of the last update.
			glm::vec3 Velocity = glm::vec3(0.0f);
			// The way ahead, from the agent. Empty when it is not moving.
			std::vector<glm::vec3> Path;
			float RemainingDistance = 0.0f;
		};

		explicit NavigationSystem(Scene& scene);
		~NavigationSystem();
		NavigationSystem(const NavigationSystem&) = delete;
		NavigationSystem& operator=(const NavigationSystem&) = delete;

		void Update(float deltaTime);

		// The way is found in the next update. Setting a destination every frame, as in a chase, is fine: an agent that arrived
		// stays so while the new one is within its StoppingDistance.
		void SetDestination(Entity entity, const glm::vec3& destination);
		void Stop(Entity entity);
		Status GetStatus(Entity entity) const;

		// The meshes as of now, for queries of scripts, which may just have made or moved one.
		const NavMeshSet& GetMeshes();
		// Bakes the entity's NavMesh from the colliders as they are now and uses it as long as the component lives. Waits for it.
		bool Bake(Entity entity, std::string& outError);
		// Draws the meshes and the agents' ways this frame.
		void DrawDebug();

	private:
		struct Agent;
		struct Crowd;

		Agent& GetAgent(Entity entity);
		Crowd* FindCrowd(UUID mesh);
		void RefreshCrowds();
		// Puts the agent on the mesh it stands on, or finds that there is none.
		bool Place(Entity entity, Agent& agent, const glm::vec3& feet);
		void Remove(Agent& agent);
		void OnAgentDestroy(entt::registry& registry, entt::entity handle);
		void OnMeshDestroy(entt::registry& registry, entt::entity handle);
		void RequestDestination(Agent& agent);
		void UpdateState(Agent& agent, float deltaTime);
		void Halt(Entity entity, Agent& agent);
		void Apply(Entity entity, Agent& agent, float deltaTime);

		Scene& m_Scene;
		NavMeshSet m_Meshes;
		std::map<UUID, Scope<Agent>> m_Agents;
		std::vector<Scope<Crowd>> m_Crowds;
	};

}
