#pragma once

#include "EditorContext.h"
#include "SearchFilter.h"

#include "Suevite/Scene/Entity.h"

#include <optional>
#include <string>
#include <vector>

namespace Suevite {

	// Tree of scene entities: search, selection, drag-and-drop re-parenting, create/copy/paste/duplicate/delete.
	class SceneHierarchyPanel
	{
	public:
		explicit SceneHierarchyPanel(EditorContext& context)
			: m_Context(context)
		{
		}

		void OnImGuiRender();
		// Whether the panel had the keyboard when last drawn (the editor's entity shortcuts work here too).
		bool IsFocused() const { return m_Focused; }
		// Shows only the entities a SearchFilter finds, as a flat list; empty shows the tree again.
		void SetSearch(const std::string& text) { m_Search = text; }

	private:
		void DrawEntityNode(Entity entity);
		// One entity's row with its selection, dragging and menu; flat rows have no children. True when it is open.
		bool DrawEntityRow(Entity entity, bool flat);
		void DrawSearchResults(Scene& scene, const SearchFilter& filter);
		void DrawCreateMenu(Entity parent);

	private:
		EditorContext& m_Context;
		bool m_PendingDelete = false;
		// A paste the menu asked for and its parent (0: a root), done once the tree is drawn.
		std::optional<UUID> m_PendingPaste;
		bool m_Focused = false;
		std::string m_Search;
		UUID m_Anchor = 0;
		std::vector<UUID> m_Visible, m_PreviousVisible;
	};

}
