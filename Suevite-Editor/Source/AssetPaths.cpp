#include "AssetPaths.h"

#include "Suevite/Asset/MaterialAsset.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Project/Project.h"

#include <algorithm>
#include <string_view>

namespace Suevite::AssetPaths {

	namespace {

		constexpr bool IsAsciiAlphanumeric(char c)
		{
			return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
		}

		// Unlike MaterialAsset::MakeFileName, which makes names, this accepts letters of every language.
		bool IsSafeName(const std::string& name)
		{
			constexpr std::string_view Forbidden = "<>:\"/\\|?*#";
			if (name.empty() || name.front() == ' ' || name.front() == '.' || name.back() == ' ' || name.back() == '.')
				return false;
			if (std::ranges::any_of(name, [&](char c) { return Forbidden.find(c) != std::string_view::npos || (static_cast<unsigned char>(c) < 0x20) || c == 0x7f; }))
				return false;
			// Windows reserves device names (CON, COM1) whatever follows the first dot. They have at most 4 characters, and with
			// everything unusual replaced MakeFileName changes nothing else in such a short name.
			std::string base = name.substr(0, name.find('.'));
			std::ranges::replace_if(base, [](char c) { return !IsAsciiAlphanumeric(c); }, '_');
			return base.size() > 4 || MaterialAsset::MakeFileName(base) == base;
		}

		std::string GetParent(const std::string& path)
		{
			const size_t slash = path.rfind('/');
			return slash == std::string::npos ? std::string() : path.substr(0, slash);
		}

		std::string GetName(const std::string& path)
		{
			return path.substr(path.rfind('/') + 1);
		}

	}

	std::string GetEditableName(const std::string& path, bool folder)
	{
		const std::string name = GetName(path);
		return folder ? name : FileSystem::PathToUtf8(FileSystem::PathFromUtf8(name).stem());
	}

	std::optional<std::string> Rename(const std::string& path, bool folder, const std::string& name, std::string& outError)
	{
		if (!IsSafeName(name))
		{
			outError = "'" + name + "' is not a safe file name";
			return std::nullopt;
		}
		const std::string oldName = GetName(path);
		const std::string newName = name + oldName.substr(GetEditableName(path, folder).size());
		if (newName == oldName)
		{
			outError = "that is its name already";
			return std::nullopt;
		}
		std::string target = GetParent(path) + "/" + newName;
		if (FileSystem::IsTaken(Project::ResolvePath(target)))
		{
			// Where letter case tells no files apart, the file itself is what has the name.
			outError = FileSystem::ToLowerAscii(newName) == FileSystem::ToLowerAscii(oldName) ? "to change only letter case, rename it to something else first" : "'" + newName + "' already exists";
			return std::nullopt;
		}
		return target;
	}

	std::optional<std::string> MoveInto(const std::string& path, const std::string& folder)
	{
		if (GetParent(path) == folder)
			return std::nullopt;
		return folder + "/" + GetName(path);
	}

}
