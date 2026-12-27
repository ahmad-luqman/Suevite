#pragma once

#include "EditorContext.h"
#include "SearchFilter.h"
#include "ThumbnailManager.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace Suevite {

	// Browses the project's Assets directory. Files are drag sources (project-relative paths) for the
	// viewport, hierarchy and inspector; double-clicking a scene opens it (a material opens in the Material Editor).
	// Images, environments, models, prefabs and materials show previews (ThumbnailManager), with a larger one and
	// details on hover. New scripts, materials and folders are made from the context menu; a model's materials can be
	// extracted to material files. Files and folders are renamed, moved by dragging them onto a folder, deleted, found by
	// name, and imported by dropping them on the editor's window.
	class ContentBrowserPanel
	{
	public:
		explicit ContentBrowserPanel(EditorContext& context)
			: m_Context(context)
		{
		}

		void OnImGuiRender();
		// Previews come from here once the renderer exists; without it the browser shows type tags only.
		void SetThumbnails(ThumbnailManager* thumbnails) { m_Thumbnails = thumbnails; }

		// Whether the panel had the keyboard when last drawn: Delete is then about the selected file, not the entities.
		bool IsFocused() const { return m_Focused; }
		// Lists the files in and below the current folder whose names a SearchFilter finds; empty shows the folder again.
		void SetSearch(const std::string& text) { m_Search = text; }
		void OnAssetMoved(const std::string& from, const std::string& to);
		// Files from outside the editor, dropped on its window: imported when next drawn, into the folder under the mouse or
		// the one shown.
		void OnFilesDropped(const std::vector<std::filesystem::path>& files) { m_DroppedFiles = files; }

		// Invoked when a file is double-clicked (the editor opens scenes, imports models, ...).
		std::function<void(const std::string& path)> OnOpenAsset;

	private:
		// `location` is shown after the name (a search result's folder).
		void DrawEntry(const std::filesystem::directory_entry& entry, float rowHeight, const std::string& location = {});
		// The current folder's path, each part of it a button that goes there.
		void DrawBreadcrumbs();
		void DrawFolder(float rowHeight);
		void DrawSearchResults(const SearchFilter& filter, float rowHeight);
		// Makes the last item, which stands for a folder, take assets and folders dragged here and files dropped on the window.
		void AcceptDrops(const std::string& folder);
		void HandleKeys();
		void BeginRename(const std::string& path, bool folder);
		void DrawRenamePrompt();
		void ImportDroppedFiles();
		void Import(bool replace);
		void DrawReplacePrompt();
		void DrawPreviewTooltip(const ThumbnailManager::Preview& preview, const std::string& relative, const std::string& fileName);

		EditorContext& m_Context;
		ThumbnailManager* m_Thumbnails = nullptr;
		float m_IconSize = 32.0f;
		std::filesystem::path m_CurrentDirectory;
		std::string m_NewItemName;
		// What the New... prompt creates.
		enum class NewItem : uint8_t
		{
			None,
			Script,
			Material,
			Shader,
			AnimationMask,
			JointMap,
			Folder
		};
		NewItem m_NewItem = NewItem::None;
		std::filesystem::path m_PendingDelete;

		// Project-relative.
		std::string m_Selected;
		// Its row was drawn this frame.
		bool m_SelectedShown = false;
		bool m_Focused = false;
		std::string m_Search;
		// The files of the project, read again once in a while: a search must not walk a large project every frame.
		struct FileList
		{
			std::vector<std::string> Files;
			std::set<std::string> Skipped;
			std::string Error;
			// ImGui::GetTime() from which it is out of date.
			double Expires = 0.0;
		};
		FileList m_AllFiles;

		// The Rename prompt; without a path there is none.
		struct RenamePrompt
		{
			std::string Path;
			bool Folder = false;
			std::string Name;
		};
		RenamePrompt m_Rename;
		// Moves wait until the list is drawn.
		struct PendingMove
		{
			std::string From;
			std::string To;
			bool Folder = false;
		};
		std::optional<PendingMove> m_PendingMove;

		std::vector<std::filesystem::path> m_DroppedFiles;
		// The folder under the mouse this frame.
		std::string m_HoveredFolder;
		// An import, kept while the Replace prompt lists what it would replace.
		struct PendingImport
		{
			std::vector<std::filesystem::path> Files;
			std::string Folder;
			std::vector<std::string> Replaced;
		};
		PendingImport m_Import;
	};

}
