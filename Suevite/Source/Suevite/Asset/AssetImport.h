#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Suevite {

	class AssetRegistry;

	// Copies files and folders from elsewhere on disk into the active project's Assets/ (asset.import, files dropped on the
	// editor). Everything is decided before anything is copied, so a refused import changes nothing.
	class AssetImport
	{
	public:
		// A folder dropped by mistake (a home folder) must not be copied file by file.
		static constexpr size_t MaxFiles = 10000;

		struct File
		{
			std::filesystem::path Source;
			// Project-relative.
			std::string Target;
			// A file has that name already, so importing replaces it.
			bool Exists = false;
			// Its .meta comes along: the file keeps the identity it had in another project, so what refers to it still finds it.
			bool KeepsIdentity = false;
		};
		struct Plan
		{
			std::vector<File> Files;
			// What the sources hold that is not imported, with the reason, as messages.
			std::vector<std::string> Skipped;
		};

		// A source folder arrives as a folder of its name inside `folder` (project-relative, created when missing). Hidden
		// files and linked folders are left out. nullopt with outError when a source cannot be read or lies in Assets/
		// already, two would get one name, or there is nothing to import.
		static std::optional<Plan> MakePlan(const AssetRegistry& assets, const std::vector<std::filesystem::path>& sources, const std::string& folder, std::string& outError);
		// Copies the plan's files, each in one step. outImported lists the targets written, also after a failure part way.
		static bool Copy(const Plan& plan, std::vector<std::string>& outImported, std::string& outError);
		// The files a .gltf names that are not there, as messages: they usually were beside it and not imported.
		static std::vector<std::string> FindMissingDependencies(const std::string& gltf);
	};

}
