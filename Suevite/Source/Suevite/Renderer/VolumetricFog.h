#pragma once

#include "Suevite/Renderer/GraphicsSettings.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>

namespace Suevite {

	// Fills the volume that volumetric fog is drawn from: a grid of cells over the view frustum, reaching from the camera to
	// the fog's VolumetricDistance. FogLighting.comp gathers the light of each cell, with shadows, and FogIntegrate.comp
	// averages it along the view rays. Each picture gets a volume of its own, without history, so captures are repeatable.
	class VolumetricFog
	{
	public:
		// frameLayout is the renderer's set 0, which the lighting pass reads. The volumes are created by Prepare.
		bool Initialize(nvrhi::IDevice* device, nvrhi::IBindingLayout* frameLayout, nvrhi::IBuffer* viewConstants, nvrhi::ISampler* pointSampler);
		// Allocates the volumes for a quality other than Off, when it changes. A failure is logged once and lasts until the
		// quality changes or Retry.
		bool Prepare(GraphicsQuality quality);
		void Retry() { m_Failed = false; }
		void Render(nvrhi::ICommandList* commands, nvrhi::IBindingSet* frameSet);
		// What FogApply.glsl samples; one unwritten texel before the first Prepare, so that descriptors are valid.
		nvrhi::ITexture* GetVolume() const { return m_Average ? m_Average : m_Fallback; }

	private:
		nvrhi::TextureHandle CreateVolume(uint32_t width, uint32_t height, uint32_t depth, const char* name);

		nvrhi::IDevice* m_Device = nullptr;
		nvrhi::IBuffer* m_ViewConstants = nullptr;
		nvrhi::ISampler* m_PointSampler = nullptr;
		nvrhi::BindingLayoutHandle m_LightingLayout, m_IntegrateLayout;
		nvrhi::ComputePipelineHandle m_LightingPipeline, m_IntegratePipeline;
		nvrhi::TextureHandle m_Fallback, m_Lighting, m_Average;
		nvrhi::BindingSetHandle m_LightingSet, m_IntegrateSet;
		GraphicsQuality m_Quality = GraphicsQuality::Off;
		bool m_Failed = false;
	};

}
