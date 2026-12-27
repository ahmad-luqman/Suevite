#pragma once

#include "EditorContext.h"
#include "Panels/TimelineEditor.h"

#include <cstdint>
#include <optional>
#include <set>
#include <string>

namespace Suevite {
	class Entity;
	// Captures keys of the selected entity's fields, or another's, and scrubs its timeline through the automation API. Keys
	// are edited on a dope sheet, as curves or as values, and an Animator's clip events on a timeline of their own.
	class PropertyAnimationPanel
	{
	public:
		explicit PropertyAnimationPanel(EditorContext& context)
			: m_Context(context)
		{}
		void OnImGuiRender();

	private:
		// A drag on a timeline: every step of it is applied to the data it began with.
		struct KeyDrag
		{
			nlohmann::json Start;
			TimelineEdit::Selection Selected;
			nlohmann::json Shown;
		};
		void DrawTimeline(Entity entity, const nlohmann::json& data);
		void ApplyToTracks(Entity entity, const nlohmann::json& tracks, const TimelineEditor::Action& action, bool holds);
		void DrawClipEvents(Entity entity);
		void DrawEventTimeline(Entity entity, const nlohmann::json& events, float duration);
		// Sets one field of a component as part of the edit that `committed` ends.
		void SetField(Entity entity, const char* component, const char* field, const nlohmann::json& value, bool committed);
		// Ends the edit that a drag in progress has open, keeping what it did.
		void DropDrags();

		EditorContext& m_Context;
		std::string m_Component = "Transform";
		std::string m_Field = "Translation";
		// The entity Capture Key reads: 0 is the selected one.
		uint64_t m_Target = 0;
		float m_Time = 0;

		// Whose keys and events the timelines' state is about.
		UUID m_Entity = 0;
		TimelineEditor m_Keys;
		std::optional<KeyDrag> m_KeyDrag;
		// The track shown as curves.
		size_t m_CurveTrack = 0;
		bool m_Snap = true;
		int m_FramesPerSecond = 30;

		TimelineEditor m_Events;
		std::optional<KeyDrag> m_EventDrag;
		std::string m_Clip;
		// By index in Animator.Events: the rows are made of them by name, and change as they are renamed.
		std::set<size_t> m_SelectedEvents;
	};
}
