#include "Panels/SkeletonPreview.h"

#include "EditorColors.h"

#include <algorithm>
#include <cmath>

namespace Suevite {

	const std::vector<glm::vec3>& SkeletonPreview::GetRest(const Ref<MeshSource>& source)
	{
		if (!source || m_Source.lock() != source)
		{
			m_Source = source;
			m_Shown = source ? SkeletonShapes::ShownNodes(*source) : std::vector<uint32_t>();
			m_Rest = source ? SkeletonShapes::RestPositions(*source) : std::vector<glm::vec3>();
		}
		return m_Rest;
	}

	int32_t SkeletonPreview::Draw(const char* id, const Ref<MeshSource>& source, std::span<const glm::vec3> positions, int32_t selected, const ImVec2& size, const std::function<ImVec4(uint32_t)>& colorOf)
	{
		const std::vector<glm::vec3>& rest = GetRest(source);
		// InvisibleButton asserts on an empty size, which a window dragged small gives.
		const ImVec2 area(std::max(size.x, 16.0f), std::max(size.y, 16.0f));
		const ImVec2 corner = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton(id, area);
		const bool hovered = ImGui::IsItemHovered(), released = ImGui::IsItemDeactivated();
		const ImGuiIO& io = ImGui::GetIO();
		if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			m_Camera.Orbit({ io.MouseDelta.x, io.MouseDelta.y });
		// The wheel is the picture's while the pointer is on it, not the window's.
		ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
		if (hovered && io.MouseWheel != 0)
			m_Camera.Move(io.MouseWheel);
		if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			m_Camera = {};

		ImDrawList& draw = *ImGui::GetWindowDrawList();
		const ImVec2 end(corner.x + area.x, corner.y + area.y);
		draw.AddRectFilled(corner, end, ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
		if (!source || positions.size() != source->Nodes.size() || rest.size() != positions.size())
		{
			draw.AddText({ corner.x + 6.0f, corner.y + 6.0f }, ImGui::GetColorU32(ImGuiCol_TextDisabled), source ? "This pose cannot show." : "No model.");
			return -1;
		}
		const std::vector<glm::vec3> projected = SkeletonShapes::Project(positions, rest, m_Shown, m_Camera, { area.x, area.y });
		const auto at = [&](uint32_t node) { return ImVec2(corner.x + projected[node].x, corner.y + projected[node].y); };
		const int32_t under = hovered ? SkeletonShapes::Pick(projected, m_Shown, { io.MousePos.x - corner.x, io.MousePos.y - corner.y }, 8.0f) : -1;
		draw.PushClipRect(corner, end, true);
		for (const uint32_t node : m_Shown)
			if (const int32_t parent = SkeletonShapes::ShownParent(*source, m_Shown, node); parent >= 0)
				draw.AddLine(at(static_cast<uint32_t>(parent)), at(node), ImGui::GetColorU32(ImGui::GetColorU32(colorOf(static_cast<uint32_t>(parent))), 0.7f), 2.0f);
		for (const uint32_t node : m_Shown)
		{
			const bool marked = static_cast<int32_t>(node) == selected;
			draw.AddCircleFilled(at(node), marked || static_cast<int32_t>(node) == under ? 5.0f : 3.0f, ImGui::GetColorU32(colorOf(node)));
			if (marked)
				draw.AddCircle(at(node), 8.0f, ImGui::GetColorU32(EditorColors::Current().Highlight), 0, 2.0f);
		}
		draw.PopClipRect();
		if (under < 0)
			return -1;
		const std::string& name = source->Nodes[static_cast<size_t>(under)].Name;
		ImGui::SetTooltip("%s", name.empty() ? "(unnamed)" : name.c_str());
		// A click, not the end of a turn.
		const ImVec2 dragged = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
		return released && std::abs(dragged.x) + std::abs(dragged.y) < io.MouseDragThreshold ? under : -1;
	}

}
