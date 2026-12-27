#pragma once

#include <optional>
#include <string>

namespace Suevite {

	// New project-relative paths for assets that the content browser renames or moves (asset.move, asset.move_folder).
	namespace AssetPaths {

		// The part of a file or folder name that Rename edits: a file keeps its extension, which says what it is.
		std::string GetEditableName(const std::string& path, bool folder);
		// `path` with another editable name. nullopt with outError when some platform could not store the name, no asset key
		// could hold it, or it is taken.
		std::optional<std::string> Rename(const std::string& path, bool folder, const std::string& name, std::string& outError);
		// `path` inside another folder; nullopt when it is there already.
		std::optional<std::string> MoveInto(const std::string& path, const std::string& folder);

	}

}
