#include "SearchFilter.h"

#include "Suevite/Core/FileSystem.h"
#include "Suevite/Scene/ComponentRegistry.h"

#include <algorithm>
#include <sstream>

namespace Suevite {

	namespace {

		bool ContainsAll(std::string_view text, const std::vector<std::string>& words)
		{
			const std::string folded = FileSystem::ToLowerAscii(std::string(text));
			return std::ranges::all_of(words, [&](const std::string& word) { return folded.find(word) != std::string::npos; });
		}

	}

	SearchFilter::SearchFilter(std::string_view text)
	{
		std::istringstream words(FileSystem::ToLowerAscii(std::string(text)));
		for (std::string word; words >> word;)
		{
			// A lone "c:" is a component name about to be typed: it must not empty the list meanwhile.
			if (!word.starts_with(ComponentPrefix))
				m_Names.push_back(word);
			else if (word.size() > ComponentPrefix.size())
				m_Components.push_back(word.substr(ComponentPrefix.size()));
		}
	}

	bool SearchFilter::Matches(Entity entity) const
	{
		if (!ContainsAll(entity.GetName(), m_Names))
			return false;
		return std::ranges::all_of(m_Components, [&](const std::string& word) {
			return std::ranges::any_of(ComponentRegistry::GetAll(), [&](const ComponentInfo& info) { return FileSystem::ToLowerAscii(info.Name).find(word) != std::string::npos && info.Has(entity); });
		});
	}

	bool SearchFilter::Matches(std::string_view text) const
	{
		if (!ContainsAll(text, m_Names))
			return false;
		const std::string folded = FileSystem::ToLowerAscii(std::string(text));
		return std::ranges::all_of(m_Components, [&](const std::string& word) { return folded.find(std::string(ComponentPrefix) + word) != std::string::npos; });
	}

}
