#pragma once

#include "TimelineEdit.h"

#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Suevite {

	// Draws keys over time, as a dope sheet (a row per track) or as curves, and turns the mouse and keyboard into edits for
	// its owner to apply; it knows no components and changes no data. Only needs ImGui.
	//
	// Click selects a key (Ctrl/Cmd adds), a drag on empty space selects a box, dragging a key moves the selection, a
	// double-click adds a key, Delete removes, the ruler scrubs. The wheel zooms and the middle button pans.
	class TimelineEditor
	{
	public:
		struct Row
		{
			std::string Label;
			std::vector<float> Times;
		};
		struct CurveKey
		{
			float Time = 0.0f;
			std::array<float, 4> Values{};
		};
		// The track that the curves show.
		struct Curve
		{
			// Its row in the selection.
			size_t Row = 0;
			size_t Lanes = 1;
			bool Stepped = false;
			std::vector<CurveKey> Keys;
		};
		struct Options
		{
			// The largest time.
			float Length = 1.0f;
			// What the ruler shows for a time of 1.
			float SecondsPerUnit = 1.0f;
			// Dragged and added keys, and the playhead, land on multiples of it; 0 is off.
			float SnapStep = 0.0f;
			std::optional<float> Playhead;
		};
		enum class ActionKind : uint8_t
		{
			None,
			// Move the selection by Delta and Lane of it by ValueDelta, counted from where the drag began.
			Move,
			// The drag is over: keep the last Move, or go back to the start.
			MoveEnded,
			MoveCancelled,
			Remove,
			// A key on Row at Time.
			Insert,
			// The playhead to Time.
			Scrub,
			ScrubEnded
		};
		struct Action
		{
			ActionKind Kind = ActionKind::None;
			float Delta = 0.0f;
			float ValueDelta = 0.0f;
			std::optional<size_t> Lane;
			size_t Row = 0;
			float Time = 0.0f;
		};

		// `id` keeps the state of one drag; a TimelineEditor shows one of the two at a time.
		Action DrawRows(const char* id, const std::vector<Row>& rows, const Options& options);
		Action DrawCurve(const char* id, const Curve& curve, const Options& options);

		TimelineEdit::Selection Selected;
		bool IsMoving() const { return m_Gesture == Gesture::Move && m_Moved; }
		// Forgets the selection and what the mouse was doing, as for another entity.
		void Reset();
		void ShowAll();

	private:
		enum class Gesture : uint8_t
		{
			None,
			Move,
			Box,
			Scrub
		};
		struct Hit
		{
			std::pair<size_t, size_t> Key;
			size_t Lane = 0;
			float Time = 0.0f;
		};
		// The part of the canvas that shows time.
		struct Area
		{
			ImVec2 Min, Max;
		};

		float ToX(const Area& area, float time, const Options& options) const;
		float ToTime(const Area& area, float x, const Options& options) const;
		void Navigate(const Area& area);
		void DrawRuler(const Area& area, const Options& options, float bottom) const;
		// What the mouse and keyboard do to the canvas item just made. `valuePerPixel` is 0 where there are no values.
		Action Interact(const Area& area, float rulerBottom, const Options& options, const std::optional<Hit>& hovered, const std::optional<size_t>& row, float valuePerPixel);

		// The visible part, as shares of Length.
		float m_ViewStart = 0.0f, m_ViewEnd = 1.0f;
		// The curves' visible values, held still during a drag.
		float m_ValueMin = 0.0f, m_ValueMax = 1.0f;
		Gesture m_Gesture = Gesture::None;
		ImVec2 m_GestureStart{ 0.0f, 0.0f };
		Hit m_Grabbed;
		float m_ValuePerPixel = 0.0f;
		bool m_Moved = false;
	};

}
