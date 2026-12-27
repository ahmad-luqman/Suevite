#pragma once

#include "Suevite/Automation/AutomationSession.h"
#include "Suevite/Automation/CommandRegistry.h"
#include "Suevite/Automation/EditorHistory.h"

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>

namespace Suevite {

	class Project;

	// Shares validated command edits between panels and automation. Owns the session's command observer
	// and transaction ownership, capturing edits on successful and failed command completion.
	class EditorContext : public CommandObserver
	{
	public:
		enum class TransactionKind
		{
			Automation,
			Field,
			Gizmo
		};

		EditorContext(CommandRegistry& commands, AutomationSession& session, EditorHistory& history);
		~EditorContext() override;
		EditorContext(const EditorContext&) = delete;
		EditorContext& operator=(const EditorContext&) = delete;
		bool BeginTransaction(const std::string& name, TransactionKind kind = TransactionKind::Automation);
		bool EndTransaction();
		bool CancelTransaction(const EditorHistory::Restore& restore);
		// A failed gesture cancel falls back to a committed edit so Undo/save remain recoverable.
		void FinishGizmoTransaction(bool cancel, const EditorHistory::Restore& restore);
		bool HasAutomationTransaction() const;
		std::string TransactionError() const;
		bool CanStartPlay(std::string& error) override;
		void OnSceneChanged();
		void EditField(const std::string& command, const nlohmann::json& params, bool changed, bool committed);
		void FinishFieldEdit();

		// Runs a GUI command. On failure the error is logged/shown and nullopt returned.
		std::optional<nlohmann::json> Execute(const std::string& command, const nlohmann::json& params = nlohmann::json::object());
		// Deletes an asset file, or a folder with everything in it; the status says so, with the command's warnings.
		bool DeleteAsset(const std::string& path, bool folder);
		// Moves or renames an asset or a folder, with what refers to it, and reports the outcome likewise.
		bool MoveAsset(const std::string& from, const std::string& to, bool folder);
		// Captures a pending authored GUI edit once, outside transactions; otherwise a no-op.
		void CommitHistory();
		// Records a scene edit made outside any command (a prefab merge after a file change) as its own undo step,
		// so undoing the next command does not also undo it. An unfinished GUI field edit is already in the scene, so
		// it lands in the same step, under its own name.
		void RecordExternalEdit(const std::string& name);
		// An asset moved (AutomationSession::OnAssetMoved). Undo entries still hold its old path, and cannot move the file
		// back: FollowMovedAssets fixes the scenes they restore, and the move itself is no undo step.
		void OnAssetMoved(const std::string& from, const std::string& to);
		// Rewrites asset references in a serialized scene that name a file which moved since.
		void FollowMovedAssets(nlohmann::json& scene) const;
		// Puts the selection on the system clipboard as text (entity.copy).
		bool CopySelection();
		// Pastes copied entities under parent (0: as roots) and selects them. Without a usable clipboard only the status
		// says so.
		bool PasteEntities(UUID parent);
		// Where a paste goes without a target of its own: beside the active entity, and inside an open prefab's root.
		UUID GetPasteParent() const;
		void SetStatus(const std::string& message, bool isError);
		// A command result's "warnings" joined with "; " (empty when it has none), for the status bar and panels.
		static std::string JoinWarnings(const nlohmann::json& result);

		CommandRegistry& Commands;
		AutomationSession& Session;
		EditorHistory& History;
		std::string StatusMessage;
		bool StatusIsError = false;
		double StatusTime = 0.0;

	private:
		void BeforeCommand(const CommandInfo& command, const nlohmann::json& params) override;
		void AfterCommand(const CommandInfo& command, const nlohmann::json& params) noexcept override;
		void ReportHistory(bool success);
		struct Transaction
		{
			TransactionKind Kind;
			bool WasDirty;
		};
		std::optional<Transaction> m_Transaction;
		bool m_UICommand = false;
		uint64_t m_CommandRevision = 0;
		std::string m_PendingName;
		std::string m_FailedField;
		// Where each moved asset of m_MovedProject went last, by its old path.
		std::map<std::string, std::string> m_MovedAssets;
		std::weak_ptr<Project> m_MovedProject;
		// The running command moved assets: AfterCommand takes the new paths into the history.
		bool m_AssetsMoved = false;
	};

	// Drag-and-drop payload type carrying a project-relative asset path.
	inline constexpr const char* AssetPayloadType = "SUEVITE_ASSET";
	// A folder of assets, by its project-relative path. Only the content browser takes one.
	inline constexpr const char* FolderPayloadType = "SUEVITE_FOLDER";
	// Drag-and-drop payload type carrying an entity ID (uint64_t).
	inline constexpr const char* EntityPayloadType = "SUEVITE_ENTITY";

}
