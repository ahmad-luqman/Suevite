#include "Suevite/Asset/AssetImport.h"

#include "Suevite/Asset/AssetRegistry.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Project/Project.h"

#include <cgltf.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <map>
#include <set>

namespace Suevite {

	namespace {

		std::filesystem::path MetaPath(std::filesystem::path path)
		{
			path += ".meta";
			return path;
		}

		bool IsHidden(const std::filesystem::path& path)
		{
			return FileSystem::PathToUtf8(path.filename()).starts_with('.');
		}

		bool IsInside(const std::filesystem::path& path, const std::filesystem::path& folder)
		{
			const auto relative = path.lexically_relative(folder);
			return !relative.empty() && *relative.begin() != "..";
		}

		// Collects a plan's files, keeping targets and identities unique.
		class Planner
		{
		public:
			explicit Planner(const AssetRegistry& assets)
				: m_Assets(assets)
			{
			}

			bool Add(const std::filesystem::path& source, const std::string& target, std::string& outError)
			{
				if (FileSystem::GetLowercaseExtension(source) == ".meta")
					return true;
				// Before the path is checked, which would only skip each file in such a folder.
				if (!CheckFoldersOnDisk(target, outError))
					return false;
				std::string problem;
				if (!m_Assets.IsAssetPath(target, problem))
				{
					m_Plan.Skipped.push_back(fmt::format("'{}': {}", FileSystem::DescribePath(source), problem));
					return true;
				}
				// Letter case alone does not tell two files apart on Windows and macOS.
				if (const auto [other, first] = m_Targets.emplace(FileSystem::ToLowerAscii(target), source); !first)
				{
					outError = fmt::format("'{}' and '{}' would both become '{}'", FileSystem::DescribePath(other->second), FileSystem::DescribePath(source), target);
					return false;
				}
				if (m_Plan.Files.size() == AssetImport::MaxFiles)
				{
					outError = fmt::format("more than {} files to import; import a smaller folder", AssetImport::MaxFiles);
					return false;
				}
				if (!CheckPlannedFolders(source, target, outError))
					return false;
				const std::filesystem::path path = Project::ResolvePath(target);
				AssetImport::File file{ source, target, FileSystem::IsTaken(path) };
				std::error_code error;
				if (file.Exists && !std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error)))
				{
					outError = fmt::format("'{}' exists and is not a file", target);
					return false;
				}
				file.KeepsIdentity = !FileSystem::IsTaken(MetaPath(path)) && ClaimIdentity(source);
				m_Plan.Files.push_back(std::move(file));
				return true;
			}

			AssetImport::Plan& GetPlan() { return m_Plan; }

		private:
			// Whether each folder the target needs is one, or is still to be made.
			bool CheckFoldersOnDisk(const std::string& target, std::string& outError)
			{
				for (size_t end = target.rfind('/'); end != std::string::npos; end = target.rfind('/', end - 1))
				{
					const std::string folder = target.substr(0, end);
					// Many files share their folders: each is looked up once, and those above it were with it.
					if (!m_Folders.insert(folder).second)
						return true;
					const std::filesystem::path path = Project::ResolvePath(folder);
					std::error_code error;
					if (FileSystem::IsTaken(path) && !std::filesystem::is_directory(path, error))
					{
						outError = fmt::format("'{}' exists and is not a folder", folder);
						return false;
					}
				}
				return true;
			}

			// Whether no planned file has the place of a folder that another needs.
			bool CheckPlannedFolders(const std::filesystem::path& source, const std::string& target, std::string& outError) const
			{
				const std::string key = FileSystem::ToLowerAscii(target);
				const auto refuse = [&](const std::filesystem::path& file, const std::string& path, const std::filesystem::path& inside) {
					outError = fmt::format("'{}' would become '{}', which has to be a folder for '{}'", FileSystem::DescribePath(file), path, FileSystem::DescribePath(inside));
					return false;
				};
				if (const auto inside = m_Targets.lower_bound(key + "/"); inside != m_Targets.end() && inside->first.starts_with(key + "/"))
					return refuse(source, target, inside->second);
				for (size_t end = key.rfind('/'); end != std::string::npos; end = key.rfind('/', end - 1))
					if (const auto file = m_Targets.find(key.substr(0, end)); file != m_Targets.end())
						return refuse(file->second, target.substr(0, end), source);
				return true;
			}

			// Whether the source has an identity that nothing in this project or import has: two assets must never share one.
			bool ClaimIdentity(const std::filesystem::path& source)
			{
				const std::filesystem::path meta = MetaPath(source);
				std::error_code error;
				if (!std::filesystem::is_regular_file(meta, error))
					return false;
				const auto text = FileSystem::ReadTextFile(meta);
				std::string ignored;
				const auto id = text ? AssetRegistry::ParseMeta(ParseJson(*text), ignored) : std::nullopt;
				return id && m_Assets.Find(*id).empty() && m_Identities.insert(*id).second;
			}

			const AssetRegistry& m_Assets;
			AssetImport::Plan m_Plan;
			std::map<std::string, std::filesystem::path> m_Targets;
			// Folders of targets that CheckFoldersOnDisk has seen.
			std::set<std::string> m_Folders;
			std::set<uint64_t> m_Identities;
		};

		bool AddFolder(Planner& planner, const std::filesystem::path& source, const std::string& target, std::string& outError)
		{
			std::error_code error;
			std::set<std::string> unnamed;
			std::vector<std::string>& skipped = planner.GetPlan().Skipped;
			for (auto it = std::filesystem::recursive_directory_iterator(source, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
			{
				if (FileSystem::SkipNonUtf8Entry(it, source, unnamed))
					continue;
				std::error_code typeError;
				const bool folder = it->is_directory(typeError);
				if (IsHidden(it->path()))
				{
					if (folder)
						it.disable_recursion_pending();
					continue;
				}
				if (folder)
				{
					// Not followed, so a link back up cannot repeat the tree.
					if (it->is_symlink(typeError))
						skipped.push_back(fmt::format("'{}': linked folders are not imported", FileSystem::DescribePath(it->path())));
					continue;
				}
				if (!it->is_regular_file(typeError))
				{
					skipped.push_back(fmt::format("'{}': not a file that can be read", FileSystem::DescribePath(it->path())));
					continue;
				}
				if (!planner.Add(it->path(), target + "/" + FileSystem::PathToGenericUtf8(it->path().lexically_relative(source)), outError))
					return false;
			}
			if (error)
			{
				outError = fmt::format("cannot read folder '{}': {}", FileSystem::DescribePath(source), FileSystem::DescribeError(error));
				return false;
			}
			for (const std::string& entry : unnamed)
				skipped.push_back(fmt::format("'{}': {}", entry, FileSystem::NonUtf8NameProblem));
			return true;
		}

		bool CopyInOneStep(const std::filesystem::path& source, const std::filesystem::path& target, std::string& outError)
		{
			const std::filesystem::path temporary = FileSystem::MakeTemporaryPath(target);
			std::error_code error;
			if (!std::filesystem::copy_file(source, temporary, error))
			{
				outError = error ? FileSystem::DescribeError(error) : "the copy was refused";
				std::error_code ignored;
				std::filesystem::remove(temporary, ignored);
				return false;
			}
			// A read-only source (a disc, a protected download) must not make an asset that cannot be saved over.
			std::filesystem::permissions(temporary, std::filesystem::perms::owner_write, std::filesystem::perm_options::add, error);
			return FileSystem::RenameReplacing(temporary, target, outError);
		}

	}

	std::optional<AssetImport::Plan> AssetImport::MakePlan(const AssetRegistry& assets, const std::vector<std::filesystem::path>& sources, const std::string& folder, std::string& outError)
	{
		if (!Project::GetActive())
		{
			outError = "no project is open";
			return std::nullopt;
		}
		std::error_code rootError;
		const std::filesystem::path projectAssets = std::filesystem::weakly_canonical(Project::GetActive()->GetAssetDirectory(), rootError);
		if (rootError)
		{
			outError = "cannot read this project's Assets/: " + FileSystem::DescribeError(rootError);
			return std::nullopt;
		}
		std::string target = FileSystem::NormalizeGeneric(folder);
		while (target.ends_with('/'))
			target.pop_back();
		if (target != Project::AssetDirectoryName && !assets.IsAssetPath(target, outError))
			return std::nullopt;

		Planner planner(assets);
		for (const std::filesystem::path& given : sources)
		{
			std::error_code error;
			std::filesystem::path source = std::filesystem::canonical(given, error);
			if (error)
			{
				outError = fmt::format("cannot read '{}': {}", FileSystem::DescribePath(given), FileSystem::DescribeError(error));
				return std::nullopt;
			}
			if (IsInside(source, projectAssets) || IsInside(projectAssets, source))
			{
				outError = fmt::format("'{}' is {} this project's Assets/: move assets with asset.move", FileSystem::DescribePath(given), IsInside(source, projectAssets) ? "already in" : "a folder holding");
				return std::nullopt;
			}
			// The name as given, not a link's target's; "Folder/" has none.
			const std::filesystem::path name = given.has_filename() && given.filename() != "." && given.filename() != ".." ? given.filename() : source.filename();
			if (!FileSystem::HasUtf8Form(name) || name.empty())
			{
				planner.GetPlan().Skipped.push_back(fmt::format("'{}': {}", FileSystem::DescribePath(given), FileSystem::NonUtf8NameProblem));
				continue;
			}
			const std::string path = target + "/" + FileSystem::PathToUtf8(name);
			const bool isFolder = std::filesystem::is_directory(source, error);
			if (!isFolder && !std::filesystem::is_regular_file(source, error))
			{
				outError = fmt::format("'{}' is neither a file nor a folder", FileSystem::DescribePath(given));
				return std::nullopt;
			}
			if (!(isFolder ? AddFolder(planner, source, path, outError) : planner.Add(source, path, outError)))
				return std::nullopt;
		}
		Plan plan = std::move(planner.GetPlan());
		if (plan.Files.empty())
		{
			outError = "nothing to import" + (plan.Skipped.empty() ? std::string() : ": " + plan.Skipped.front());
			return std::nullopt;
		}
		return plan;
	}

	bool AssetImport::Copy(const Plan& plan, std::vector<std::string>& outImported, std::string& outError)
	{
		for (const File& file : plan.Files)
		{
			const std::filesystem::path target = Project::ResolvePath(file.Target);
			std::error_code error;
			std::filesystem::create_directories(target.parent_path(), error);
			std::string problem = error ? FileSystem::DescribeError(error) : std::string();
			// The identity first: a file without it would be given a new one by whoever sees it meanwhile.
			if (problem.empty() && file.KeepsIdentity && !CopyInOneStep(MetaPath(file.Source), MetaPath(target), problem) && problem.empty())
				problem = "cannot copy its metadata";
			if (problem.empty() && CopyInOneStep(file.Source, target, problem))
			{
				outImported.push_back(file.Target);
				continue;
			}
			if (file.KeepsIdentity)
				std::filesystem::remove(MetaPath(target), error);
			outError = fmt::format("cannot import '{}': {} ({} of {} files were imported)", file.Target, problem, outImported.size(), plan.Files.size());
			return false;
		}
		return true;
	}

	std::vector<std::string> AssetImport::FindMissingDependencies(const std::string& gltf)
	{
		std::vector<std::string> missing;
		const std::filesystem::path path = Project::ResolvePath(gltf);
		const auto text = FileSystem::ReadTextFile(path);
		const auto document = text ? ParseJson(*text) : nlohmann::json();
		if (!document.is_object())
			return missing;
		for (const char* list : { "buffers", "images" })
		{
			const auto entries = document.find(list);
			if (entries == document.end() || !entries->is_array())
				continue;
			for (const auto& entry : *entries)
			{
				const auto uri = entry.is_object() ? entry.find("uri") : entry.end();
				if (!entry.is_object() || uri == entry.end() || !uri->is_string() || uri->get_ref<const std::string&>().starts_with("data:"))
					continue;
				std::string name = uri->get<std::string>();
				name.resize(cgltf_decode_uri(name.data()));
				if (!FileSystem::Exists(path.parent_path() / FileSystem::PathFromUtf8(name)))
					missing.push_back(fmt::format("'{}' needs '{}', which is not there: import it too, or the folder that holds both", gltf, name));
			}
		}
		return missing;
	}

}
