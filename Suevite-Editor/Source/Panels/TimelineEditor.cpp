#include "Panels/TimelineEditor.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Suevite {

	namespace {

		constexpr float KeyRadius = 5.0f;
		// How far the mouse may miss a key.
		constexpr float HitRadius = 8.0f;
		constexpr float MinimumView = 0.001f;
		constexpr float CurveHeight = 200.0f;
		constexpr ImU32 LaneColors[] = { IM_COL32(230, 90, 90, 255), IM_COL32(110, 200, 100, 255), IM_COL32(90, 140, 240, 255), IM_COL32(210, 180, 80, 255) };
		constexpr ImU32 SelectedColor = IM_COL32(255, 170, 40, 255);

		void DrawKey(ImDrawList& draw, ImVec2 center, bool selected, ImU32 color)
		{
			draw.AddNgonFilled(center, KeyRadius, selected ? SelectedColor : color, 4);
			draw.AddNgon(center, KeyRadius, IM_COL32(20, 20, 20, 255), 4);
		}

		// 1, 2 or 5 times a power of ten, at least `minimum`.
		float RoundStep(float minimum)
		{
			const float power = std::pow(10.0f, std::floor(std::log10(std::max(minimum, 1e-6f))));
			for (const float factor : { 1.0f, 2.0f, 5.0f })
				if (power * factor >= minimum)
					return power * factor;
			return power * 10.0f;
		}

	}

	void TimelineEditor::Reset()
	{
		Selected.clear();
		m_Gesture = Gesture::None;
		m_Moved = false;
	}

	void TimelineEditor::ShowAll()
	{
		m_ViewStart = 0.0f;
		m_ViewEnd = 1.0f;
	}

	float TimelineEditor::ToX(const Area& area, float time, const Options& options) const
	{
		return area.Min.x + (time / options.Length - m_ViewStart) / (m_ViewEnd - m_ViewStart) * (area.Max.x - area.Min.x);
	}

	float TimelineEditor::ToTime(const Area& area, float x, const Options& options) const
	{
		return (m_ViewStart + (x - area.Min.x) / (area.Max.x - area.Min.x) * (m_ViewEnd - m_ViewStart)) * options.Length;
	}

	void TimelineEditor::Navigate(const Area& area)
	{
		const ImGuiIO& io = ImGui::GetIO();
		const float width = area.Max.x - area.Min.x;
		float size = m_ViewEnd - m_ViewStart;
		if (ImGui::IsItemHovered())
		{
			// Otherwise the window would scroll too.
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
			if (io.MouseWheel != 0.0f)
			{
				const float at = std::clamp((io.MousePos.x - area.Min.x) / width, 0.0f, 1.0f);
				const float zoomed = std::clamp(size * std::pow(0.8f, io.MouseWheel), MinimumView, 1.0f);
				m_ViewStart += at * (size - zoomed);
				size = zoomed;
			}
		}
		if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
			m_ViewStart -= io.MouseDelta.x / width * size;
		m_ViewStart = std::clamp(m_ViewStart, 0.0f, 1.0f - size);
		m_ViewEnd = m_ViewStart + size;
	}

	void TimelineEditor::DrawRuler(const Area& area, const Options& options, float bottom) const
	{
		ImDrawList& draw = *ImGui::GetWindowDrawList();
		const float seconds = options.Length * options.SecondsPerUnit;
		const float shown = seconds * (m_ViewEnd - m_ViewStart);
		// A label needs about 60 pixels.
		const float step = RoundStep(shown * 60.0f / std::max(area.Max.x - area.Min.x, 1.0f));
		const int decimals = std::clamp(static_cast<int>(std::ceil(-std::log10(step))), 0, 4);
		const float firstMark = std::ceil(seconds * m_ViewStart / step) * step;
		// The steps leave few marks: at most one for every 60 pixels.
		const int marks = static_cast<int>((seconds * m_ViewEnd + step * 0.001f - firstMark) / step) + 1;
		for (int i = 0; i < marks; i++)
		{
			const float mark = firstMark + static_cast<float>(i) * step;
			const float x = ToX(area, mark / options.SecondsPerUnit, options);
			draw.AddLine(ImVec2(x, area.Min.y), ImVec2(x, area.Max.y), ImGui::GetColorU32(ImGuiCol_Separator, 0.5f));
			draw.AddText(ImVec2(x + 3.0f, area.Min.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), fmt::format("{:.{}f}s", mark, decimals).c_str());
		}
		draw.AddLine(ImVec2(area.Min.x, bottom), ImVec2(area.Max.x, bottom), ImGui::GetColorU32(ImGuiCol_Separator));
	}

	TimelineEditor::Action TimelineEditor::Interact(const Area& area, float rulerBottom, const Options& options, const std::optional<Hit>& hovered, const std::optional<size_t>& row, float valuePerPixel)
	{
		const ImGuiIO& io = ImGui::GetIO();
		const auto snapped = [&](float time) { return std::clamp(TimelineEdit::Snap(time, options.SnapStep), 0.0f, options.Length); };
		if (m_Gesture == Gesture::None)
		{
			if (!ImGui::IsItemHovered())
				return {};
			if (ImGui::IsWindowFocused() && !Selected.empty() && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
				return { .Kind = ActionKind::Remove };
			if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				return {};
			m_GestureStart = io.MousePos;
			m_Moved = false;
			if (io.MousePos.y < rulerBottom)
				m_Gesture = Gesture::Scrub;
			else if (hovered)
			{
				if (io.KeyCtrl && Selected.contains(hovered->Key))
				{
					Selected.erase(hovered->Key);
					return {};
				}
				if (!io.KeyCtrl && !Selected.contains(hovered->Key))
					Selected.clear();
				Selected.insert(hovered->Key);
				m_Grabbed = *hovered;
				m_ValuePerPixel = valuePerPixel;
				m_Gesture = Gesture::Move;
			}
			else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				if (row)
					return { .Kind = ActionKind::Insert, .Row = *row, .Time = snapped(ToTime(area, io.MousePos.x, options)) };
			}
			else
			{
				if (!io.KeyCtrl)
					Selected.clear();
				m_Gesture = Gesture::Box;
			}
		}
		const bool released = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
		if (m_Gesture == Gesture::Scrub)
		{
			if (released)
				m_Gesture = Gesture::None;
			return { .Kind = released ? ActionKind::ScrubEnded : ActionKind::Scrub, .Time = snapped(ToTime(area, io.MousePos.x, options)) };
		}
		if (m_Gesture != Gesture::Move)
			return {};
		if (released || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		{
			m_Gesture = Gesture::None;
			if (!std::exchange(m_Moved, false))
				return {};
			return { .Kind = released ? ActionKind::MoveEnded : ActionKind::MoveCancelled };
		}
		float dx = io.MousePos.x - m_GestureStart.x, dy = io.MousePos.y - m_GestureStart.y;
		// A click that trembles must not move the key.
		if (!m_Moved && std::max(std::abs(dx), std::abs(dy)) < io.MouseDragThreshold * 0.5f)
			return {};
		m_Moved = true;
		if (io.KeyShift && m_ValuePerPixel != 0.0f)
			(std::abs(dx) > std::abs(dy) ? dy : dx) = 0.0f;
		Action action{ .Kind = ActionKind::Move };
		// Straight up or down is about the value: the time must not snap meanwhile.
		if (dx != 0.0f)
			action.Delta = TimelineEdit::Snap(m_Grabbed.Time + ToTime(area, area.Min.x + dx, options) - ToTime(area, area.Min.x, options), options.SnapStep) - m_Grabbed.Time;
		if (m_ValuePerPixel != 0.0f)
		{
			action.ValueDelta = -dy * m_ValuePerPixel;
			action.Lane = m_Grabbed.Lane;
		}
		return action;
	}

	TimelineEditor::Action TimelineEditor::DrawRows(const char* id, const std::vector<Row>& rows, const Options& options)
	{
		std::erase_if(Selected, [&](const auto& key) { return key.first >= rows.size() || key.second >= rows[key.first].Times.size(); });
		const float rowHeight = ImGui::GetFrameHeight();
		float labels = 60.0f;
		for (const Row& row : rows)
			labels = std::max(labels, ImGui::CalcTextSize(row.Label.c_str()).x + 12.0f);
		const float available = std::max(ImGui::GetContentRegionAvail().x, 120.0f);
		labels = std::min(labels, available * 0.4f);

		const ImVec2 origin = ImGui::GetCursorScreenPos();
		// Room for whole keys at both ends.
		const Area area{ ImVec2(origin.x + labels + KeyRadius, origin.y), ImVec2(origin.x + available - KeyRadius, origin.y + rowHeight * static_cast<float>(rows.size() + 1)) };
		const float rulerBottom = origin.y + rowHeight;
		ImGui::InvisibleButton(id, ImVec2(available, area.Max.y - area.Min.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
		Navigate(area);
		const auto rowCenter = [&](size_t row) { return rulerBottom + (static_cast<float>(row) + 0.5f) * rowHeight; };

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		std::optional<size_t> hoveredRow;
		std::optional<Hit> hovered;
		if (!rows.empty() && mouse.y >= rulerBottom && mouse.y < area.Max.y)
			hoveredRow = std::min(static_cast<size_t>((mouse.y - rulerBottom) / rowHeight), rows.size() - 1);
		// The column may be too narrow for the name.
		if (hoveredRow && m_Gesture == Gesture::None && mouse.x < origin.x + labels)
			ImGui::SetItemTooltip("%s", rows[*hoveredRow].Label.c_str());
		if (hoveredRow)
		{
			float best = HitRadius;
			for (size_t key = 0; key < rows[*hoveredRow].Times.size(); key++)
			{
				const float time = rows[*hoveredRow].Times[key];
				if (const float distance = std::abs(ToX(area, time, options) - mouse.x); distance <= best)
				{
					best = distance;
					hovered = Hit{ { *hoveredRow, key }, 0, time };
				}
			}
		}

		ImDrawList& draw = *ImGui::GetWindowDrawList();
		draw.PushClipRect(origin, ImVec2(origin.x + available, area.Max.y), true);
		DrawRuler(area, options, rulerBottom);
		const bool boxing = m_Gesture == Gesture::Box;
		const ImVec2 boxMin(std::min(mouse.x, m_GestureStart.x), std::min(mouse.y, m_GestureStart.y)), boxMax(std::max(mouse.x, m_GestureStart.x), std::max(mouse.y, m_GestureStart.y));
		for (size_t row = 0; row < rows.size(); row++)
		{
			const float y = rowCenter(row);
			if (row % 2 == 0)
				draw.AddRectFilled(ImVec2(origin.x, y - rowHeight * 0.5f), ImVec2(origin.x + available, y + rowHeight * 0.5f), ImGui::GetColorU32(ImGuiCol_TableRowBgAlt));
			draw.PushClipRect(origin, ImVec2(origin.x + labels, area.Max.y), true);
			draw.AddText(ImVec2(origin.x + 4.0f, y - ImGui::GetTextLineHeight() * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), rows[row].Label.c_str());
			draw.PopClipRect();
		}
		draw.PushClipRect(ImVec2(origin.x + labels, origin.y), ImVec2(origin.x + available, area.Max.y), true);
		for (size_t row = 0; row < rows.size(); row++)
			for (size_t key = 0; key < rows[row].Times.size(); key++)
			{
				const ImVec2 center(ToX(area, rows[row].Times[key], options), rowCenter(row));
				if (boxing && center.x >= boxMin.x && center.x <= boxMax.x && center.y >= boxMin.y && center.y <= boxMax.y)
					Selected.emplace(row, key);
				DrawKey(draw, center, Selected.contains({ row, key }), ImGui::GetColorU32(ImGuiCol_Text));
			}
		if (options.Playhead)
			draw.AddLine(ImVec2(ToX(area, *options.Playhead, options), origin.y), ImVec2(ToX(area, *options.Playhead, options), area.Max.y), ImGui::GetColorU32(ImGuiCol_SliderGrabActive), 2.0f);
		if (boxing)
			draw.AddRect(boxMin, boxMax, ImGui::GetColorU32(ImGuiCol_SliderGrabActive));
		draw.PopClipRect();
		draw.PopClipRect();
		if (boxing && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
			m_Gesture = Gesture::None;
		return Interact(area, rulerBottom, options, hovered, hoveredRow, 0.0f);
	}

	TimelineEditor::Action TimelineEditor::DrawCurve(const char* id, const Curve& curve, const Options& options)
	{
		std::erase_if(Selected, [&](const auto& key) { return key.first != curve.Row || key.second >= curve.Keys.size(); });
		const float available = std::max(ImGui::GetContentRegionAvail().x, 120.0f);
		constexpr float Labels = 60.0f;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float rulerBottom = origin.y + ImGui::GetFrameHeight();
		const Area area{ ImVec2(origin.x + Labels + KeyRadius, origin.y), ImVec2(origin.x + available - KeyRadius, rulerBottom + CurveHeight) };
		ImGui::InvisibleButton(id, ImVec2(available, area.Max.y - area.Min.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
		Navigate(area);

		// Under a drag the scale would run away from the mouse.
		if (m_Gesture != Gesture::Move && !curve.Keys.empty())
		{
			m_ValueMin = m_ValueMax = curve.Keys.front().Values[0];
			for (const CurveKey& key : curve.Keys)
				for (size_t lane = 0; lane < curve.Lanes; lane++)
				{
					m_ValueMin = std::min(m_ValueMin, key.Values[lane]);
					m_ValueMax = std::max(m_ValueMax, key.Values[lane]);
				}
			const float margin = std::max((m_ValueMax - m_ValueMin) * 0.1f, 0.05f + std::abs(m_ValueMax) * 0.01f);
			m_ValueMin -= margin;
			m_ValueMax += margin;
		}
		const float valuePerPixel = (m_ValueMax - m_ValueMin) / CurveHeight;
		const auto toY = [&](float value) { return area.Max.y - (value - m_ValueMin) / valuePerPixel; };

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		std::optional<Hit> hovered;
		float best = HitRadius * HitRadius;
		for (size_t key = 0; key < curve.Keys.size(); key++)
			for (size_t lane = 0; lane < curve.Lanes; lane++)
			{
				const float dx = ToX(area, curve.Keys[key].Time, options) - mouse.x, dy = toY(curve.Keys[key].Values[lane]) - mouse.y;
				if (dx * dx + dy * dy <= best)
				{
					best = dx * dx + dy * dy;
					hovered = Hit{ { curve.Row, key }, lane, curve.Keys[key].Time };
				}
			}

		ImDrawList& draw = *ImGui::GetWindowDrawList();
		draw.PushClipRect(origin, ImVec2(origin.x + available, area.Max.y), true);
		DrawRuler(area, options, rulerBottom);
		const float step = RoundStep((m_ValueMax - m_ValueMin) / 5.0f);
		// At most five, by the step; counted, as adding to a value beyond a float's precision would never reach the end.
		for (int i = 0; i <= 5; i++)
		{
			const float mark = (std::ceil(m_ValueMin / step) + static_cast<float>(i)) * step;
			if (mark > m_ValueMax)
				break;
			draw.AddLine(ImVec2(area.Min.x, toY(mark)), ImVec2(area.Max.x, toY(mark)), ImGui::GetColorU32(ImGuiCol_Separator, 0.5f));
			draw.AddText(ImVec2(origin.x + 4.0f, toY(mark) - ImGui::GetTextLineHeight() * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), fmt::format("{:g}", std::abs(mark) < step * 0.001f ? 0.0f : mark).c_str());
		}
		draw.PushClipRect(ImVec2(area.Min.x - KeyRadius, rulerBottom), ImVec2(area.Max.x + KeyRadius, area.Max.y), true);
		const bool boxing = m_Gesture == Gesture::Box;
		const ImVec2 boxMin(std::min(mouse.x, m_GestureStart.x), std::min(mouse.y, m_GestureStart.y)), boxMax(std::max(mouse.x, m_GestureStart.x), std::max(mouse.y, m_GestureStart.y));
		for (size_t lane = 0; lane < curve.Lanes; lane++)
		{
			const auto point = [&](size_t key) { return ImVec2(ToX(area, curve.Keys[key].Time, options), toY(curve.Keys[key].Values[lane])); };
			for (size_t key = 0; key < curve.Keys.size(); key++)
			{
				const ImVec2 from = point(key);
				if (key == 0)
					draw.AddLine(ImVec2(area.Min.x, from.y), from, LaneColors[lane], 1.5f);
				if (key + 1 == curve.Keys.size())
					draw.AddLine(from, ImVec2(std::max(area.Max.x, from.x), from.y), LaneColors[lane], 1.5f);
				else if (curve.Stepped)
				{
					const ImVec2 to = point(key + 1);
					draw.AddLine(from, ImVec2(to.x, from.y), LaneColors[lane], 1.5f);
					draw.AddLine(ImVec2(to.x, from.y), to, LaneColors[lane], 1.5f);
				}
				else
					draw.AddLine(from, point(key + 1), LaneColors[lane], 1.5f);
			}
			for (size_t key = 0; key < curve.Keys.size(); key++)
			{
				const ImVec2 center = point(key);
				if (boxing && center.x >= boxMin.x && center.x <= boxMax.x && center.y >= boxMin.y && center.y <= boxMax.y)
					Selected.emplace(curve.Row, key);
				DrawKey(draw, center, Selected.contains({ curve.Row, key }), LaneColors[lane]);
			}
		}
		if (boxing)
			draw.AddRect(boxMin, boxMax, ImGui::GetColorU32(ImGuiCol_SliderGrabActive));
		draw.PopClipRect();
		if (options.Playhead)
			draw.AddLine(ImVec2(ToX(area, *options.Playhead, options), origin.y), ImVec2(ToX(area, *options.Playhead, options), area.Max.y), ImGui::GetColorU32(ImGuiCol_SliderGrabActive), 2.0f);
		draw.PopClipRect();
		if (boxing && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
			m_Gesture = Gesture::None;
		return Interact(area, rulerBottom, options, hovered, curve.Row, valuePerPixel);
	}

}
