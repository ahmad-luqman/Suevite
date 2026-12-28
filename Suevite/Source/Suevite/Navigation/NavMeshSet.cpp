#include "Suevite/Navigation/NavMeshSet.h"

#include "Suevite/Asset/AssetManager.h"
#include "Suevite/Math/Random.h"
#include "Suevite/Renderer/DebugDraw.h"
#include "Suevite/Renderer/IrradianceVolumes.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <tuple>
#include <utility>

namespace Suevite {

	namespace {

		// Meshes over the same ground differ by their cells.
		constexpr float SameGround = 0.5f;

	}

	void NavMeshSet::SetMesh(UUID entity, Ref<const NavMeshData> mesh)
	{
		m_Overrides[entity] = std::move(mesh);
	}

	void NavMeshSet::ClearMesh(UUID entity)
	{
		m_Overrides.erase(entity);
	}

	void NavMeshSet::Refresh(Scene& scene)
	{
		const std::vector<Mesh> before = std::exchange(m_Meshes, {});
		for (auto [handle, component] : scene.GetAllEntitiesWith<NavMeshComponent>().each())
		{
			const Entity entity(handle, &scene);
			if (!component.Enabled || scene.IsEntityPendingDestruction(entity))
				continue;
			const UUID uuid = entity.GetUUID();
			const auto override = m_Overrides.find(uuid);
			const Ref<const NavMeshData> data = override != m_Overrides.end() ? override->second : AssetManager::GetNavMesh(component.Mesh);
			const auto frame = GetVolumeFrame(scene.GetWorldTransform(entity));
			if (!data || !frame)
				continue;
			const auto known = std::ranges::find_if(before, [&](const Mesh& mesh) { return mesh.Entity == uuid && mesh.Surface->GetData() == data; });
			if (Ref<NavMeshSurface> surface = known != before.end() ? known->Surface : NavMeshSurface::Create(data))
				m_Meshes.push_back({ uuid, *frame, glm::inverse(*frame), std::move(surface) });
		}
		std::ranges::sort(m_Meshes, {}, [](const Mesh& mesh) { return static_cast<uint64_t>(mesh.Entity); });
	}

	std::optional<NavMeshSet::Place> NavMeshSet::FindNearest(const glm::vec3& position, float maxDistance, float agentRadius) const
	{
		struct Candidate
		{
			Place Ground;
			float Distance = 0.0f;
			float Radius = 0.0f;
			bool Fits = false;
		};
		std::vector<Candidate> candidates;
		for (const Mesh& mesh : m_Meshes)
			if (const auto point = mesh.Surface->FindNearest(mesh.GetLocal(position), maxDistance))
			{
				const glm::vec3 world = mesh.GetWorld(point->Position);
				const float radius = mesh.Surface->GetData()->Agent.AgentRadius;
				candidates.push_back({ { &mesh, *point, world }, glm::distance(world, position), radius, radius >= agentRadius - 1e-3f });
			}
		if (std::ranges::any_of(candidates, &Candidate::Fits))
			std::erase_if(candidates, [](const Candidate& candidate) { return !candidate.Fits; });
		if (candidates.empty())
			return std::nullopt;
		const float nearest = std::ranges::min(candidates, {}, &Candidate::Distance).Distance;
		std::erase_if(candidates, [&](const Candidate& candidate) { return candidate.Distance > nearest + SameGround; });
		// Too small, all of them: the largest then.
		return std::ranges::min(candidates, {}, [](const Candidate& candidate) { return std::tuple(candidate.Fits ? candidate.Radius : -candidate.Radius, candidate.Distance); }).Ground;
	}

	std::optional<NavMeshSet::Path> NavMeshSet::FindPath(const glm::vec3& from, const glm::vec3& to, float maxDistance, float agentRadius) const
	{
		const auto start = FindNearest(from, maxDistance, agentRadius);
		if (!start)
			return std::nullopt;
		const NavMeshSurface& surface = *start->On->Surface;
		const auto end = surface.FindNearest(start->On->GetLocal(to), maxDistance);
		if (!end)
			return std::nullopt;
		auto found = surface.FindPath(start->Point, *end);
		if (!found)
			return std::nullopt;
		Path path{ std::move(found->Points), found->Complete, 0.0f };
		for (glm::vec3& point : path.Points)
			point = start->On->GetWorld(point);
		path.Length = GetPathLength(path.Points);
		return path;
	}

	std::optional<NavMeshSurface::RayHit> NavMeshSet::Raycast(const glm::vec3& from, const glm::vec3& to, float maxDistance, float agentRadius) const
	{
		const auto start = FindNearest(from, maxDistance, agentRadius);
		if (!start)
			return std::nullopt;
		auto hit = start->On->Surface->Raycast(start->Point, start->On->GetLocal(to));
		if (hit)
		{
			hit->Position = start->On->GetWorld(hit->Position);
			hit->Normal = glm::mat3(start->On->ToWorld) * hit->Normal;
		}
		return hit;
	}

	std::optional<glm::vec3> NavMeshSet::GetRandomPoint(Random& random) const
	{
		float area = 0.0f;
		for (const Mesh& mesh : m_Meshes)
			area += mesh.Surface->GetData()->GetArea();
		float rest = random.Float() * area;
		for (const Mesh& mesh : m_Meshes)
		{
			const float part = mesh.Surface->GetData()->GetArea();
			if (rest < part || &mesh == &m_Meshes.back())
				return mesh.GetWorld(mesh.Surface->GetRandomPoint(random).Position);
			rest -= part;
		}
		return std::nullopt;
	}

	std::optional<glm::vec3> NavMeshSet::GetRandomPoint(const glm::vec3& center, float radius, Random& random, float agentRadius) const
	{
		const auto place = FindNearest(center, DefaultReach, agentRadius);
		if (!place)
			return std::nullopt;
		return place->On->GetWorld(place->On->Surface->GetRandomPoint(place->Point, radius, random).Position);
	}

	float GetPathLength(const std::vector<glm::vec3>& points)
	{
		float length = 0.0f;
		for (size_t i = 1; i < points.size(); i++)
			length += glm::distance(points[i - 1], points[i]);
		return length;
	}

	void DrawNavMesh(const NavMeshData& mesh, const glm::mat4& toWorld)
	{
		const glm::vec4 outline(0.15f, 0.8f, 1.0f, 1.0f), inner(0.15f, 0.8f, 1.0f, 0.25f);
		// Off the ground, which would hide them.
		const glm::vec3 lift(0.0f, mesh.GetCellHeight(), 0.0f);
		// From corner to corner, over the detail vertices between them: straight lines would run through bumps.
		std::vector<std::pair<float, glm::vec3>> edge;
		for (const NavMeshData::Tile& tile : mesh.Tiles)
		{
			auto details = std::span(tile.DetailVertices);
			for (size_t index = 0; index < tile.Polygons.size(); index++)
			{
				const NavMeshData::Polygon& polygon = tile.Polygons[index];
				const uint32_t count = polygon.GetVertexCount();
				const auto own = details.first(polygon.DetailVertices);
				details = details.subspan(polygon.DetailVertices);
				for (uint32_t i = 0; i < count; i++)
				{
					const uint16_t neighbor = polygon.Neighbors[i];
					// Each edge between two polygons once.
					if (neighbor < NavMeshData::TileEdge && neighbor < index)
						continue;
					const glm::vec3 from = mesh.GetVertex(tile, polygon.Vertices[i]), to = mesh.GetVertex(tile, polygon.Vertices[(i + 1) % count]);
					const glm::vec2 start(from.x, from.z), way = glm::vec2(to.x, to.z) - start;
					edge.assign({ { 0.0f, from }, { 1.0f, to } });
					for (const glm::vec3& vertex : own)
					{
						const glm::vec2 offset = glm::vec2(vertex.x, vertex.z) - start;
						const float along = glm::dot(offset, way) / std::max(glm::dot(way, way), 1e-6f);
						if (along > 0.0f && along < 1.0f && glm::length(offset - way * along) < mesh.Agent.CellSize * 0.1f)
							edge.emplace_back(along, vertex);
					}
					std::ranges::sort(edge, {}, &std::pair<float, glm::vec3>::first);
					const auto place = [&](const glm::vec3& point) { return glm::vec3(toWorld * glm::vec4(point + lift, 1.0f)); };
					for (size_t part = 1; part < edge.size(); part++)
						DebugDraw::Line(place(edge[part - 1].second), place(edge[part].second), neighbor == NavMeshData::None ? outline : inner);
				}
			}
		}
	}

	void DrawNavPath(const NavMeshSet& meshes, const std::vector<glm::vec3>& points)
	{
		const glm::vec4 color(1.0f, 0.75f, 0.1f, 1.0f);
		const glm::vec3 lift(0.0f, 0.1f, 0.0f);
		constexpr float Stride = 0.5f;
		constexpr float MaxStrides = 200.0f;
		for (size_t i = 1; i < points.size(); i++)
		{
			// The corners are straight lines apart as seen from above; the ground between them is not.
			const auto strides = static_cast<int>(std::clamp(std::ceil(glm::distance(points[i - 1], points[i]) / Stride), 1.0f, MaxStrides));
			glm::vec3 last = points[i - 1];
			for (int stride = 1; stride <= strides; stride++)
			{
				glm::vec3 next = glm::mix(points[i - 1], points[i], static_cast<float>(stride) / static_cast<float>(strides));
				if (stride < strides)
					if (const auto ground = meshes.FindNearest(next, 2.0f))
						next.y = ground->Position.y;
				DebugDraw::Line(last + lift, next + lift, color);
				last = next;
			}
		}
		if (!points.empty())
			DebugDraw::Sphere(points.back() + lift, 0.15f, color, 12);
	}

}
