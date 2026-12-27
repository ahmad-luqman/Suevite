#pragma once

#include "Suevite/Scene/Entity.h"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	class Scene;

	// Entities as a JSON document that travels as text (entity.copy, entity.paste, the editor's clipboard):
	//   { "Format": "SueviteEntities", "Version": 4, "Entities": [ ...records as in scene files, parents first... ] }
	// It may hold several trees, so any number of records have Parent 0. A copied root carries its world transform, which it
	// keeps wherever it is pasted. Assets are named by path, so a document also pastes into another project that has them.
	class EntityClipboard
	{
	public:
		static constexpr const char* FormatName = "SueviteEntities";

		// The trees below `entities` (one inside another's tree goes along with it), in the given order.
		static nlohmann::json Copy(Scene& scene, const std::vector<Entity>& entities);
		// Adds the document's trees with fresh IDs under parent, or as roots, and returns their roots. References among
		// the pasted entities follow them; others keep their IDs, as a duplicate's do, and outWarnings names those that lead
		// to no entity here and the assets this project lacks. On failure nothing is left in the scene.
		static std::optional<std::vector<Entity>> Paste(Scene& scene, const nlohmann::json& document, Entity parent, std::vector<std::string>& outWarnings, std::string& outError);
		// Reads clipboard text, which may be anything: nullopt, with the reason, unless it is such a document.
		static std::optional<nlohmann::json> FromText(std::string_view text, std::string& outError);
	};

}
