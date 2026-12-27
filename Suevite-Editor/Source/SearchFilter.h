#pragma once

#include "Suevite/Scene/Entity.h"

#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	// What a panel's search box asks for: words that must all match, in any letter case (A-Z only). In the hierarchy a word
	// "c:light" asks for a component whose name contains "light" rather than for the entity's name.
	class SearchFilter
	{
	public:
		static constexpr std::string_view ComponentPrefix = "c:";

		SearchFilter() = default;
		explicit SearchFilter(std::string_view text);

		// Nothing to look for: the panel shows everything as usual.
		bool IsEmpty() const { return m_Names.empty() && m_Components.empty(); }
		bool Matches(Entity entity) const;
		// Every word is in the text; "c:" has no meaning here, so such a word matches as it is written.
		bool Matches(std::string_view text) const;

	private:
		std::vector<std::string> m_Names;
		std::vector<std::string> m_Components;
	};

}
