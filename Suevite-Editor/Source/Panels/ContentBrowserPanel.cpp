#include "Panels/ContentBrowserPanel.h"

#include "AssetPaths.h"
#include "EditorColors.h"
#include "JointAssetDraft.h"
#include "Panels/PreviewImage.h"
#include "Panels/SkippedEntriesNote.h"
#include "ThumbnailManager.h"

#include "Suevite/Automation/EditorCommandSchemas.h"
#include "Suevite/Asset/AssetKey.h"
#include "Suevite/Asset/AssetManager.h"
#include "Suevite/Animation/AnimationJointMap.h"
#include "Suevite/Animation/AnimationMask.h"
#include "Suevite/Asset/MaterialAsset.h"
#include "Suevite/Asset/SurfaceShader.h"
#include "Suevite/Asset/MeshSource.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Core/Timer.h"
#include "Suevite/Project/Project.h"
#include "Suevite/Renderer/PreviewRenderer.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

namespace Suevite {

	namespace {

		const char* s_ScriptTemplate = R"(-- %s: attach to an entity with a Script component. Code-editor types (lua-language-server): Suevite's Docs/suevite.d.lua.
---@class %s: SueviteScript
local %s = {}

-- Editable per entity in the inspector.
%s.Properties = {
	Speed = 5.0,
}

function %s:OnCreate()
end

function %s:OnUpdate(dt)
end

return %s
)";

		std::string MakeScript(const std::string& name)
		{
			std::string text = s_ScriptTemplate;
			size_t position;
			while ((position = text.find("%s")) != std::string::npos)
				text.replace(position, 2, name);
			return text;
		}

		const char* KindName(ThumbnailKind kind)
		{
			switch (kind)
			{
				case ThumbnailKind::Image:
					return "Image";
				case ThumbnailKind::Environment:
					return "HDR environment";
				case ThumbnailKind::Model:
					return "Model";
				case ThumbnailKind::Prefab:
					return "Prefab";
				case ThumbnailKind::Material:
					return "Material";
				default:
					return "File";
			}
		}

		const char* IconFor(const std::filesystem::path& path, bool directory)
		{
			if (directory)
				return "[DIR]";
			const std::string extension = FileSystem::PathToUtf8(path.extension());
			if (extension == ".bscene")
				return "[SCN]";
			if (extension == ".bprefab")
				return "[PFB]";
			if (extension == MaterialAsset::Extension)
				return "[MAT]";
			if (extension == SurfaceShaderCompiler::Extension || extension == SurfaceShaderCompiler::IncludeExtension)
				return "[SHD]";
			if (extension == ".lua")
				return "[LUA]";
			if (extension == ".gltf" || extension == ".glb")
				return "[MDL]";
			if (extension == ".ktx2" || extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".hdr" || extension == ".tga")
				return "[IMG]";
			if (extension == ".wav" || extension == ".mp3" || extension == ".flac" || extension == ".ogg" || extension == ".opus")
				return "[SND]";
			return "[FILE]";
		}

		std::vector<std::string> ToText(const std::vector<std::filesystem::path>& paths)
		{
			std::vector<std::string> text;
			text.reserve(paths.size());
			for (const std::filesystem::path& path : paths)
				text.push_back(FileSystem::PathToUtf8(path));
			return text;
		}

	}

	void ContentBrowserPanel::OnImGuiRender()
	{
		ImGui::Begin(EditorCommandSchemas::ContentBrowserTitle);
		const Ref<Project>& project = Project::GetActive();
		if (!project)
		{
			ImGui::TextDisabled("No project open.");
			ImGui::End();
			return;
		}

		const std::filesystem::path root = project->GetAssetDirectory();
		std::error_code error;
		if (m_CurrentDirectory.empty() || !std::filesystem::is_directory(m_CurrentDirectory, error) || Project::MakeRelative(m_CurrentDirectory).rfind("Assets", 0) != 0)
			m_CurrentDirectory = root;

		m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
		m_HoveredFolder.clear();
		m_SelectedShown = false;

		DrawBreadcrumbs();
		ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - 160.0f, 80.0f));
		ImGui::InputTextWithHint("##Search", "Search this folder", &m_Search, ImGuiInputTextFlags_EscapeClearsAll);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(150.0f);
		ImGui::SliderFloat("##IconSize", &m_IconSize, 16.0f, 96.0f, "Icons %.0f px");
		ImGui::Separator();

		const float rowHeight = std::max(m_IconSize, ImGui::GetTextLineHeight());
		if (const SearchFilter filter(m_Search); filter.IsEmpty())
			DrawFolder(rowHeight);
		else
			DrawSearchResults(filter, rowHeight);
		HandleKeys();
		if (const std::optional<PendingMove> move = std::exchange(m_PendingMove, std::nullopt))
			if (m_Context.MoveAsset(move->From, move->To, move->Folder) && m_Selected == move->From)
				m_Selected = move->To;
		ImportDroppedFiles();

		if (ImGui::BeginPopupContextWindow("ContentContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
		{
			if (ImGui::MenuItem("New Script..."))
			{
				m_NewItem = NewItem::Script;
				m_NewItemName = "NewScript";
			}
			if (ImGui::MenuItem("New Material..."))
			{
				m_NewItem = NewItem::Material;
				m_NewItemName = "NewMaterial";
			}
			if (ImGui::MenuItem("New Surface Shader..."))
			{
				m_NewItem = NewItem::Shader;
				m_NewItemName = "NewShader";
			}
			if (ImGui::MenuItem("New Animation Mask..."))
			{
				m_NewItem = NewItem::AnimationMask;
				m_NewItemName = "NewMask";
			}
			if (ImGui::MenuItem("New Joint Map..."))
			{
				m_NewItem = NewItem::JointMap;
				m_NewItemName = "NewJointMap";
			}
			if (ImGui::MenuItem("New Folder..."))
			{
				m_NewItem = NewItem::Folder;
				m_NewItemName = "NewFolder";
			}
			ImGui::Separator();
			if (ImGui::MenuItem("Clear Thumbnail Cache", nullptr, false, m_Thumbnails != nullptr))
			{
				if (m_Context.Execute("editor.clear_thumbnails"))
					m_Context.SetStatus("Clearing the thumbnail cache; previews are made again", false);
			}
			ImGui::EndPopup();
		}

		if (m_NewItem != NewItem::None)
			ImGui::OpenPopup("NewItem");
		if (ImGui::BeginPopupModal("NewItem", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			const char* label = "Folder name:";
			if (m_NewItem == NewItem::Script)
				label = "Script name:";
			else if (m_NewItem == NewItem::Material)
				label = "Material name:";
			else if (m_NewItem == NewItem::Shader)
				label = "Surface shader name:";
			else if (m_NewItem == NewItem::AnimationMask)
				label = "Animation mask name:";
			else if (m_NewItem == NewItem::JointMap)
				label = "Joint map name:";
			ImGui::TextUnformatted(label);
			ImGui::InputText("##ItemName", &m_NewItemName);
			const bool jointAsset = m_NewItem == NewItem::AnimationMask || m_NewItem == NewItem::JointMap;
			std::string nameProblem;
			// asset.write replaces what is there, so these names must be free.
			std::optional<std::string> jointAssetPath;
			if (jointAsset)
				jointAssetPath = JointAssetEdit::MakeNewAssetPath(m_CurrentDirectory, m_NewItemName, m_NewItem == NewItem::AnimationMask ? AnimationMask::Extension : AnimationJointMap::Extension, nameProblem);
			else if (m_NewItem == NewItem::Script && FileSystem::Exists(m_CurrentDirectory / FileSystem::PathFromUtf8(m_NewItemName + ".lua")))
				nameProblem = "'" + m_NewItemName + ".lua' already exists";
			else if (m_NewItem == NewItem::Shader && FileSystem::Exists(m_CurrentDirectory / FileSystem::PathFromUtf8(m_NewItemName + std::string(SurfaceShaderCompiler::Extension))))
				nameProblem = "'" + m_NewItemName + std::string(SurfaceShaderCompiler::Extension) + "' already exists";
			// A material's name must already be a safe file name on every platform (no device names such as CON).
			const bool valid = jointAsset ? jointAssetPath.has_value() : nameProblem.empty() && !m_NewItemName.empty() && m_NewItemName.find_first_of("/\\.:") == std::string::npos && (m_NewItem != NewItem::Material || MaterialAsset::MakeFileName(m_NewItemName) == m_NewItemName);
			if (!nameProblem.empty())
				ImGui::TextColored(EditorColors::Warning(), "%s", nameProblem.c_str());
			ImGui::BeginDisabled(!valid);
			if (ImGui::Button("Create"))
			{
				switch (m_NewItem)
				{
					case NewItem::Script:
						m_Context.Execute("asset.write", { { "path", Project::MakeRelative(m_CurrentDirectory / FileSystem::PathFromUtf8(m_NewItemName + ".lua")) }, { "content", MakeScript(m_NewItemName) } });
						break;
					case NewItem::Material:
					{
						const std::string path = Project::MakeRelative(m_CurrentDirectory / FileSystem::PathFromUtf8(m_NewItemName + std::string(MaterialAsset::Extension)));
						if (m_Context.Execute("material.create", { { "path", path } }) && OnOpenAsset)
							OnOpenAsset(path);
						break;
					}
					case NewItem::Shader:
						m_Context.Execute("asset.write", { { "path", Project::MakeRelative(m_CurrentDirectory / FileSystem::PathFromUtf8(m_NewItemName + std::string(SurfaceShaderCompiler::Extension))) }, { "content", std::string(SurfaceShaderCompiler::Template) } });
						break;
					case NewItem::AnimationMask:
					case NewItem::JointMap:
						// An empty list is a valid file of either kind.
						if (jointAssetPath && m_Context.Execute("asset.write", { { "path", *jointAssetPath }, { "content", "{ \"Joints\": [] }\n" } }) && OnOpenAsset)
							OnOpenAsset(*jointAssetPath);
						break;
					case NewItem::Folder:
						m_Context.Execute("asset.create_folder", { { "path", Project::MakeRelative(m_CurrentDirectory / FileSystem::PathFromUtf8(m_NewItemName)) } });
						break;
					case NewItem::None:
						break;
				}
				m_NewItem = NewItem::None;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
			{
				m_NewItem = NewItem::None;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		DrawRenamePrompt();
		DrawReplacePrompt();

		if (!m_PendingDelete.empty())
			ImGui::OpenPopup("ConfirmDelete");
		if (ImGui::BeginPopupModal("ConfirmDelete", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Delete '%s'? This cannot be undone.", Project::MakeRelative(m_PendingDelete).c_str());
			if (ImGui::Button("Delete"))
			{
				m_Context.DeleteAsset(Project::MakeRelative(m_PendingDelete), std::filesystem::is_directory(m_PendingDelete, error));
				m_PendingDelete.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
			{
				m_PendingDelete.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		ImGui::End();
	}

	void ContentBrowserPanel::DrawBreadcrumbs()
	{
		const std::string current = Project::MakeRelative(m_CurrentDirectory);
		for (size_t start = 0; start < current.size();)
		{
			const size_t end = std::min(current.find('/', start), current.size());
			const std::string folder = current.substr(0, end);
			if (start > 0)
			{
				ImGui::SameLine(0.0f, 2.0f);
				ImGui::TextDisabled("/");
				ImGui::SameLine(0.0f, 2.0f);
			}
			ImGui::PushID(folder.c_str());
			// The ID keeps a folder named like a label's "##" from hiding its name.
			if (ImGui::SmallButton((current.substr(start, end - start) + "###Folder").c_str()))
				m_CurrentDirectory = Project::ResolvePath(folder);
			AcceptDrops(folder);
			ImGui::PopID();
			start = end + 1;
		}
	}

	void ContentBrowserPanel::DrawFolder(float rowHeight)
	{
		const AssetManager::FolderListing listing = AssetManager::ListFolder(m_CurrentDirectory);
		if (!listing.Error.empty())
			ImGui::TextColored(EditorColors::Warning(), "%s", listing.Error.c_str());
		DrawSkippedEntriesNote(listing.Skipped);

		// Only rows on screen ask for previews: a folder with more files than the preview cache holds must not
		// cycle the cache every frame.
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(listing.Entries.size()), rowHeight + ImGui::GetStyle().ItemSpacing.y);
		while (clipper.Step())
			for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
				DrawEntry(listing.Entries[static_cast<size_t>(row)], rowHeight);
	}

	void ContentBrowserPanel::DrawSearchResults(const SearchFilter& filter, float rowHeight)
	{
		if (ImGui::GetTime() >= m_AllFiles.Expires)
		{
			const Timer timer;
			m_AllFiles.Files = AssetManager::ListAssets({}, &m_AllFiles.Error, &m_AllFiles.Skipped);
			// At most a twentieth of the time goes into it, however large the project.
			m_AllFiles.Expires = ImGui::GetTime() + std::max(1.0, 20.0 * static_cast<double>(timer.Elapsed()));
		}
		if (!m_AllFiles.Error.empty())
			ImGui::TextColored(EditorColors::Warning(), "%s", m_AllFiles.Error.c_str());
		DrawSkippedEntriesNote(m_AllFiles.Skipped);

		const std::string below = Project::MakeRelative(m_CurrentDirectory) + "/";
		std::vector<const std::string*> found;
		for (const std::string& file : m_AllFiles.Files)
			if (file.starts_with(below) && filter.Matches(std::string_view(file).substr(file.rfind('/') + 1)))
				found.push_back(&file);
		if (found.empty())
			ImGui::TextDisabled("No file in or below this folder matches.");
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(found.size()), rowHeight + ImGui::GetStyle().ItemSpacing.y);
		while (clipper.Step())
			for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
			{
				const std::string& file = *found[static_cast<size_t>(row)];
				const size_t slash = file.rfind('/');
				std::error_code ignored;
				DrawEntry(std::filesystem::directory_entry(Project::ResolvePath(file), ignored), rowHeight, slash > below.size() ? file.substr(below.size(), slash - below.size()) : std::string());
			}
	}

	void ContentBrowserPanel::AcceptDrops(const std::string& folder)
	{
		// The drag that brings files from another program holds no item here, but the button may still look pressed.
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
			m_HoveredFolder = folder;
		if (!ImGui::BeginDragDropTarget())
			return;
		for (const char* type : { AssetPayloadType, FolderPayloadType })
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type))
			{
				const std::string from = static_cast<const char*>(payload->Data);
				if (const auto to = AssetPaths::MoveInto(from, folder); to && from != folder)
					m_PendingMove = PendingMove{ from, *to, type == FolderPayloadType };
			}
		ImGui::EndDragDropTarget();
	}

	void ContentBrowserPanel::HandleKeys()
	{
		if (!m_Focused || m_Selected.empty() || ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
			return;
		const bool rename = ImGui::IsKeyPressed(ImGuiKey_F2, false);
		if (!rename && !ImGui::IsKeyPressed(ImGuiKey_Delete, false))
			return;
		// It may be gone, or out of sight in another folder, where a key must not reach it.
		const std::filesystem::path path = Project::ResolvePath(m_Selected);
		std::error_code error;
		if (!m_SelectedShown || !std::filesystem::exists(path, error))
			return;
		if (rename)
			BeginRename(m_Selected, std::filesystem::is_directory(path, error));
		else
			m_PendingDelete = path;
	}

	void ContentBrowserPanel::OnAssetMoved(const std::string& from, const std::string& to)
	{
		if (m_Selected == from)
			m_Selected = to;
		m_AllFiles.Expires = 0.0;
	}

	void ContentBrowserPanel::BeginRename(const std::string& path, bool folder)
	{
		m_Rename = { path, folder, AssetPaths::GetEditableName(path, folder) };
	}

	void ContentBrowserPanel::DrawRenamePrompt()
	{
		if (m_Rename.Path.empty())
			return;
		if (!ImGui::IsPopupOpen("Rename"))
			ImGui::OpenPopup("Rename");
		if (!ImGui::BeginPopupModal("Rename", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
			return;
		ImGui::Text("New name of '%s':", m_Rename.Path.c_str());
		if (ImGui::IsWindowAppearing())
			ImGui::SetKeyboardFocusHere();
		const bool entered = ImGui::InputText("##Name", &m_Rename.Name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		std::string problem;
		const auto target = AssetPaths::Rename(m_Rename.Path, m_Rename.Folder, m_Rename.Name, problem);
		if (target)
			ImGui::TextDisabled("%s", target->c_str());
		else
			ImGui::TextColored(EditorColors::Warning(), "%s", problem.c_str());
		ImGui::BeginDisabled(!target);
		const bool confirmed = (ImGui::Button("Rename") || entered) && target;
		ImGui::EndDisabled();
		ImGui::SameLine();
		const bool cancelled = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
		if (confirmed && target)
			m_PendingMove = PendingMove{ m_Rename.Path, *target, m_Rename.Folder };
		if (confirmed || cancelled)
		{
			m_Rename = {};
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	void ContentBrowserPanel::ImportDroppedFiles()
	{
		if (m_DroppedFiles.empty())
			return;
		std::vector<std::filesystem::path> files = std::exchange(m_DroppedFiles, {});
		if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
		{
			m_Context.SetStatus("Close the open prompt before dropping files", true);
			return;
		}
		m_Import = { std::move(files), m_HoveredFolder.empty() ? Project::MakeRelative(m_CurrentDirectory) : m_HoveredFolder, {} };
		// What would be replaced is asked about first.
		const auto plan = m_Context.Execute("asset.import", { { "files", ToText(m_Import.Files) }, { "folder", m_Import.Folder }, { "dryRun", true } });
		if (!plan)
			m_Import = {};
		else if ((*plan)["replaced"].empty())
			Import(false);
		else
			m_Import.Replaced = (*plan)["replaced"].get<std::vector<std::string>>();
	}

	void ContentBrowserPanel::Import(bool replace)
	{
		const PendingImport import = std::exchange(m_Import, {});
		const auto result = m_Context.Execute("asset.import", { { "files", ToText(import.Files) }, { "folder", import.Folder }, { "replace", replace } });
		m_AllFiles.Expires = 0.0;
		if (!result)
			return;
		const std::string warnings = EditorContext::JoinWarnings(*result);
		if (!warnings.empty())
			SV_WARN("Import: {}", warnings);
		m_Context.SetStatus(fmt::format("Imported {} file(s) into {}{}", (*result)["files"].size(), import.Folder, warnings.empty() ? "" : " with warnings: see Console"), !warnings.empty());
	}

	void ContentBrowserPanel::DrawReplacePrompt()
	{
		if (m_Import.Replaced.empty())
			return;
		if (!ImGui::IsPopupOpen("Replace Files"))
			ImGui::OpenPopup("Replace Files");
		if (!ImGui::BeginPopupModal("Replace Files", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
			return;
		constexpr size_t Shown = 10;
		ImGui::Text("%zu file(s) in the project have the same name:", m_Import.Replaced.size());
		for (size_t i = 0; i < std::min(m_Import.Replaced.size(), Shown); i++)
			ImGui::BulletText("%s", m_Import.Replaced[i].c_str());
		if (m_Import.Replaced.size() > Shown)
			ImGui::TextDisabled("and %zu more", m_Import.Replaced.size() - Shown);
		ImGui::TextUnformatted("Replace them? This cannot be undone.");
		if (ImGui::Button("Replace"))
		{
			Import(true);
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		{
			m_Import = {};
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	void ContentBrowserPanel::DrawEntry(const std::filesystem::directory_entry& entry, float rowHeight, const std::string& location)
	{
		std::error_code error;
		const bool directory = entry.is_directory(error);
		const std::string fileName = FileSystem::PathToUtf8(entry.path().filename());
		const std::string relative = Project::MakeRelative(entry.path());
		ImGui::PushID(relative.c_str());

		// One row per file: the preview (or a type tag) in an icon-sized square, then the name.
		const ThumbnailManager::Preview* preview = !directory && m_Thumbnails ? m_Thumbnails->Get(relative) : nullptr;
		const ImVec2 rowMin = ImGui::GetCursorScreenPos();
		if (ImGui::Selectable("##Item", m_Selected == relative, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, rowHeight)))
			m_Selected = relative;
		m_SelectedShown |= m_Selected == relative;
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float textY = rowMin.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
		if (preview && preview->Texture)
			DrawPreviewImage(drawList, *preview, rowMin, m_IconSize);
		else
			drawList->AddText(ImVec2(rowMin.x, textY), ImGui::GetColorU32(ImGuiCol_TextDisabled), IconFor(entry.path(), directory));
		const float iconWidth = std::max(m_IconSize, ImGui::CalcTextSize("[FILE]").x);
		drawList->AddText(ImVec2(rowMin.x + iconWidth + 6.0f, textY), ImGui::GetColorU32(ImGuiCol_Text), fileName.c_str());
		if (!location.empty())
			drawList->AddText(ImVec2(rowMin.x + iconWidth + 18.0f + ImGui::CalcTextSize(fileName.c_str()).x, textY), ImGui::GetColorU32(ImGuiCol_TextDisabled), ("in " + location).c_str());

		if (directory)
			AcceptDrops(relative);
		if (ImGui::BeginDragDropSource())
		{
			ImGui::SetDragDropPayload(directory ? FolderPayloadType : AssetPayloadType, relative.c_str(), relative.size() + 1);
			ImGui::TextUnformatted(relative.c_str());
			ImGui::EndDragDropSource();
		}
		if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
		{
			if (directory)
				m_CurrentDirectory = entry.path();
			else if (OnOpenAsset)
				OnOpenAsset(relative);
		}
		if (preview && hovered && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			DrawPreviewTooltip(*preview, relative, fileName);
		if (ImGui::BeginPopupContextItem())
		{
			if (ImGui::MenuItem("Copy path"))
				ImGui::SetClipboardText(relative.c_str());
			if (AssetManager::IsMeshFile(relative) && ImGui::MenuItem("Extract Materials"))
			{
				// Next to the model, in a Materials folder (material.extract's default).
				if (const auto result = m_Context.Execute("material.extract", { { "model", relative } }))
				{
					// Textures with problems render without that texture: say so instead of reporting a plain success.
					const std::string warnings = EditorContext::JoinWarnings(*result);
					if (!warnings.empty())
						SV_WARN("Extract Materials: {}", warnings);
					m_Context.SetStatus(fmt::format("Extracted {} material(s) from {}{}", (*result)["materials"].size(), relative, warnings.empty() ? "" : " with warnings: see Console"), !warnings.empty());
				}
			}
			if (FileSystem::GetLowercaseExtension(entry.path()) == ".bprefab" && ImGui::MenuItem("Create Variant"))
			{
				if (const auto result = m_Context.Execute("prefab.variant", { { "base", relative } }))
				{
					const std::string warnings = EditorContext::JoinWarnings(*result);
					if (!warnings.empty())
						SV_WARN("Create Variant: {}", warnings);
					m_Context.SetStatus(fmt::format("Created {}{}", (*result)["path"].get<std::string>(), warnings.empty() ? "" : " with warnings: see Console"), !warnings.empty());
				}
			}
			if (ImGui::MenuItem("Rename...", "F2"))
				BeginRename(relative, directory);
			if (ImGui::MenuItem("Delete", "Del"))
				m_PendingDelete = entry.path();
			ImGui::EndPopup();
		}
		ImGui::PopID();
	}

	void ContentBrowserPanel::DrawPreviewTooltip(const ThumbnailManager::Preview& preview, const std::string& relative, const std::string& fileName)
	{
		if (!ImGui::BeginTooltip())
			return;
		ImGui::TextUnformatted(fileName.c_str());
		ImGui::TextDisabled("%s", KindName(preview.Kind));
		if (preview.Texture)
			DrawPreviewSquare(preview, static_cast<float>(PreviewRenderer::OutputSize));
		if (preview.Status == ThumbnailManager::State::Pending)
			ImGui::TextDisabled("Making a preview...");
		else if (preview.Status == ThumbnailManager::State::Failed)
			ImGui::TextColored(EditorColors::Error(), "No preview: %s", preview.Error.c_str());
		for (const std::string& line : preview.Details)
			ImGui::TextUnformatted(line.c_str());
		// A model's materials, each on a sphere: those its preview read when it was made, or the model's when the open
		// scene has it loaded. Never loaded here: a whole glTF would stall the frame.
		std::vector<ThumbnailManager::Preview::Material> loaded;
		if (preview.Materials.empty() && preview.Kind == ThumbnailKind::Model)
		{
			if (const Ref<MeshSource> mesh = AssetManager::FindLoadedMesh(relative))
				loaded = ThumbnailManager::ListMaterials(*mesh);
		}
		const std::vector<ThumbnailManager::Preview::Material>& materials = preview.Materials.empty() ? loaded : preview.Materials;
		if (!materials.empty())
		{
			static constexpr size_t ShownMaterials = 8;
			static constexpr float Sphere = 48.0f;
			ImGui::Separator();
			for (size_t i = 0; i < std::min(materials.size(), ShownMaterials); i++)
			{
				DrawPreviewSquare(*m_Thumbnails->GetMaterial(MakeSubAssetKey(relative, ImportedMaterialMarker, static_cast<uint32_t>(i)), materials[i].Values), Sphere);
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(materials[i].Name.c_str());
			}
			if (materials.size() > ShownMaterials)
				ImGui::TextDisabled("and %zu more", materials.size() - ShownMaterials);
		}
		ImGui::EndTooltip();
	}

}
