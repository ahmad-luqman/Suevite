#include "Suevite/Scene/EntityClipboard.h"

#include "Suevite/Asset/AssetKey.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Math/Math.h"
#include "Suevite/Project/Project.h"
#include "Suevite/Scene/ComponentRegistry.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Scene.h"
#include "Suevite/Scene/SceneSerializer.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <set>

namespace Suevite {

	namespace {

		using json = nlohmann::json;

		bool CheckDocument(const json& document, std::string& outError)
		{
			const auto format = document.is_object() ? document.find("Format") : document.end();
			if (format == document.end() || *format != EntityClipboard::FormatName)
			{
				outError = fmt::format("not copied entities (expected an object with \"Format\": \"{}\")", EntityClipboard::FormatName);
				return false;
			}
			const auto version = document.find("Version");
			if (version == document.end() || !version->is_number_integer() || *version < 1 || *version > SceneSerializer::FormatVersion)
			{
				outError = fmt::format("copied entities need a Version from 1 to {}", SceneSerializer::FormatVersion);
				return false;
			}
			const auto entities = document.find("Entities");
			if (entities == document.end() || !entities->is_array() || entities->empty())
			{
				outError = "copied entities need a non-empty 'Entities' array";
				return false;
			}
			return true;
		}

		json ToJson(const glm::vec3& value)
		{
			return { value.x, value.y, value.z };
		}

		bool IsMissingAsset(const std::string& key)
		{
			if (key.empty() || key.starts_with("builtin://") || !Project::GetActive())
				return false;
			return !FileSystem::Exists(Project::ResolvePath(GetAssetSource(key)));
		}

		void CollectWarnings(Scene& scene, const std::vector<Entity>& pasted, std::vector<std::string>& outWarnings)
		{
			std::set<std::string> missingAssets;
			for (Entity entity : pasted)
				for (const ComponentInfo& info : ComponentRegistry::GetAll())
				{
					if ((info.EntityFields.empty() && info.AssetFields.empty()) || !info.Has(entity))
						continue;
					json data = info.Serialize(entity);
					for (const std::string& field : info.EntityFields)
						ForEachFieldValue(data, field, [&](const json& value, const std::string& label) {
							const uint64_t id = value.get<uint64_t>();
							if (id != 0 && !scene.GetEntityByUUID(UUID(id)))
								outWarnings.push_back(fmt::format("'{}': {}.{} names entity {}, which was not copied and is not in this scene", entity.GetName(), info.Name, label, id));
						});
					for (const std::string& field : info.AssetFields)
						ForEachFieldValue(data, field, [&](const json& value, const std::string&) {
							if (value.is_string() && IsMissingAsset(value.get_ref<const std::string&>()))
								missingAssets.insert(value.get<std::string>());
						});
				}
			for (const std::string& asset : missingAssets)
				outWarnings.push_back("this project has no '" + asset + "'");
		}

	}

	json EntityClipboard::Copy(Scene& scene, const std::vector<Entity>& entities)
	{
		json records = json::array();
		for (Entity root : scene.GetEntityRoots(entities))
		{
			json tree = SceneSerializer::SerializeEntityTree(root);
			// A root already has its world transform, exactly as authored.
			if (root.GetParent())
			{
				TransformComponent world;
				world.SetTransform(scene.GetWorldTransform(root));
				tree[0]["Components"]["Transform"] = { { "Translation", ToJson(world.Translation) }, { "Rotation", ToJson(glm::degrees(Math::EulerFromQuat(world.Rotation))) }, { "Scale", ToJson(world.Scale) } };
			}
			for (json& record : tree)
				records.push_back(std::move(record));
		}
		return { { "Format", FormatName }, { "Version", SceneSerializer::FormatVersion }, { "Entities", std::move(records) } };
	}

	std::optional<std::vector<Entity>> EntityClipboard::Paste(Scene& scene, const json& document, Entity parent, std::vector<std::string>& outWarnings, std::string& outError)
	{
		if (!CheckDocument(document, outError))
			return std::nullopt;
		auto created = SceneSerializer::DeserializeEntities(scene, document["Entities"], outError);
		if (!created)
			return std::nullopt;
		std::vector<Entity> roots;
		for (Entity entity : *created)
			if (!entity.GetParent())
				roots.push_back(entity);
		if (parent)
			for (Entity root : roots)
				if (!scene.SetParent(root, parent, true))
				{
					outError = fmt::format("cannot paste under '{}': the hierarchy would be deeper than {} levels", parent.GetName(), Scene::MaxHierarchyDepth);
					for (Entity added : roots)
						scene.DestroyEntity(added);
					return std::nullopt;
				}
		CollectWarnings(scene, *created, outWarnings);
		return roots;
	}

	std::optional<json> EntityClipboard::FromText(std::string_view text, std::string& outError)
	{
		json document = ParseJson(text, outError);
		if (document.is_discarded() || !CheckDocument(document, outError))
			return std::nullopt;
		return document;
	}

}
