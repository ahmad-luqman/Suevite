#pragma once

#include "Suevite/Animation/SkeletonShapes.h"

#include <imgui.h>

#include <functional>
#include <span>
#include <vector>

namespace Suevite {

	// A model's skeleton in a panel: a line per bone and a dot per joint, colored by the panel. Dragging turns it, the wheel
	// zooms, a double click looks from the start again, and hovering a joint names it. The geometry is SkeletonShapes'.
	class SkeletonPreview
	{
	public:
		// Draws `positions` (one per node of `source`, model space), sized by the rest pose. Returns the joint clicked, or -1.
		int32_t Draw(const char* id, const Ref<MeshSource>& source, std::span<const glm::vec3> positions, int32_t selected, const ImVec2& size, const std::function<ImVec4(uint32_t)>& colorOf);
		// Where the nodes of the model drawn last, or of `source`, are at rest.
		const std::vector<glm::vec3>& GetRest(const Ref<MeshSource>& source);

	private:
		SkeletonCamera m_Camera;
		// What the lists below were read from; weak, so a closed window keeps no model alive.
		std::weak_ptr<MeshSource> m_Source;
		std::vector<uint32_t> m_Shown;
		std::vector<glm::vec3> m_Rest;
	};

}
