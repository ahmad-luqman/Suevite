#pragma once

#include "Panels/JointAssetPanel.h"
#include "Panels/SkeletonPreview.h"

#include "Suevite/Automation/EditorCommandSchemas.h"

namespace Suevite {

	// Edits one .banimmask in its own window: the joints of a preview model as a tree, each listed at a weight or taking the
	// weight of the nearest listed joint above it (0 with none, once the mask lists anything), as layers read the mask
	// (AnimationMaskWeights), over a picture of the skeleton colored by those weights. Without a model the file's entries are a plain list.
	class AnimationMaskPanel final : public JointAssetPanel<AnimationMask>
	{
	public:
		static constexpr const char* Title = EditorCommandSchemas::AnimationMaskTitle;

		explicit AnimationMaskPanel(EditorContext& context)
			: JointAssetPanel(context, Title, { &m_Model })
		{
		}

		PreviewModel& GetModel() { return m_Model; }
		// Marks a joint of the model (empty: none); false when it has no such joint.
		bool Select(const std::string& joint);

	protected:
		void DrawBody() override;
		nlohmann::json DescribeBody() const override;
		void OnOpened() override;

	private:
		void DrawSkeleton(const std::vector<float>& weights);
		void DrawTree();
		void DrawNode(uint32_t node, const std::vector<std::vector<uint32_t>>& children, const std::vector<float>& weights);
		void DrawEntries();

		PreviewModel m_Model;
		SkeletonPreview m_Skeleton;
		// By name, so it survives a reloaded model.
		std::string m_Selected;
		// The list shows the marked joint's row next time it draws.
		bool m_ScrollToSelected = false;
	};

}
