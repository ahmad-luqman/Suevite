#pragma once

#include "Suevite/Renderer/GraphicsSettings.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <vector>

namespace Suevite {

	struct PostProcessComponent;

	// Screen-space reflections: the lighting pass writes what each opaque pixel reflects of its probe or the sky beside the
	// color, and these passes put in its place what a ray through the picture's own depths meets. They work on the frame alone.
	class ScreenReflections
	{
	public:
		// What they read and, for the color, write. All of the scene targets' size.
		struct Targets
		{
			nvrhi::ITexture* Color = nullptr;
			nvrhi::ITexture* Depth = nullptr;
			nvrhi::ITexture* Normals = nullptr;
		};

		// Makes everything for targets of this size. False, with nothing kept, when something cannot be made; `outProblem` says what.
		bool Create(nvrhi::IDevice* device, const Targets& targets, nvrhi::IBuffer* viewConstants, nvrhi::IShader* fullscreen, nvrhi::ISampler* linear, nvrhi::ISampler* point, const char*& outProblem);
		void Reset() { *this = ScreenReflections{}; }

		// What the lighting pass of opaque surfaces draws into beside the color (PBRPass.glsl).
		nvrhi::ITexture* GetReflection() const { return m_Reflection; }
		nvrhi::ITexture* GetSpecular() const { return m_Specular; }
		// ViewConstants::ScreenReflections.
		static glm::vec4 GetConstants(const PostProcessComponent& settings, GraphicsQuality quality);

		// `area` is the rendered part of the targets, from their top left corner.
		void Render(nvrhi::ICommandList* commands, glm::uvec2 area);

	private:
		nvrhi::TextureHandle m_Reflection, m_Specular, m_ColorChain, m_DepthChain, m_Light, m_Radius;
		nvrhi::FramebufferHandle m_TraceFramebuffer, m_ColorFramebuffer;
		std::vector<nvrhi::BindingSetHandle> m_ChainSets; // By level.
		nvrhi::BindingSetHandle m_TraceSet, m_CompositeSet;
		nvrhi::ComputePipelineHandle m_ChainPipeline;
		nvrhi::GraphicsPipelineHandle m_TracePipeline, m_CompositePipeline;
	};

}
