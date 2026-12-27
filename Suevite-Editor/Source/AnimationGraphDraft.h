#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <string>
#include <functional>
#include <vector>

namespace Suevite {
	// Headless graph working copy: reference-preserving edits and validation shared by the panel and tests.
	class AnimationGraphDraft
	{
	public:
		bool Load(const std::string& path, std::string& error);
		bool SetData(const nlohmann::json& data, std::string& error);
		bool Validate(std::string& error) const;
		bool IsDirty() const { return Data != m_Saved; }
		void MarkSaved()
		{
			m_Saved = Data;
			ExternalChange = false;
		}
		bool RenameState(size_t index, const std::string& name);
		bool RenameParameter(size_t index, const std::string& name);
		void SetParameterType(size_t index, const std::string& type);
		void RemoveState(size_t index);
		// The center of a state's node in the diagram: its Position, or for a state without one its place in a grid by index.
		glm::vec2 GetPosition(size_t index) const;
		// Moving one state gives every state its Position: a grid place would change when a state before it is removed.
		void MoveState(size_t index, glm::vec2 position);
		// Gives a new state a free place, if the states have places of their own.
		void PlaceNewState(size_t index);
		void RemoveParameter(size_t index);
		static nlohmann::json Default();
		// Of a state's node.
		static constexpr glm::vec2 NodeSize{ 150.0f, 44.0f };
		bool OnFileChanged(std::string& error);
		// Coalesce active widget drags: the panel records once after a completed edit.
		void Record();
		bool Undo();
		bool Redo();

		std::string Path;
		nlohmann::json Data;
		bool ExternalChange = false;

	private:
		nlohmann::json m_Saved;
		std::vector<nlohmann::json> m_Undo, m_Redo;
	};
	// A name text buffer independent of ImGui frames. Rejected text stays pending until corrected or cancelled.
	struct AnimationGraphNameEdit
	{
		std::string Text;
		bool Pending = false;
		std::string Problem;
		void Sync(const std::string& current);
		void Cancel(const std::string& current);
		bool Commit(const std::function<bool(const std::string&)>& rename);
	};

}
