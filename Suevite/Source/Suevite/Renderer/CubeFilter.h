#pragma once

#include <nvrhi/nvrhi.h>

#include <cstdint>

namespace Suevite {

	// Makes of a picture of all directions what surfaces of each roughness reflect of it: the sky's (SceneRenderer) and those of
	// reflection probes (ReflectionBaker).
	class CubeFilter
	{
	public:
		bool Initialize(nvrhi::IDevice* device);
		// An RGBA16F cube these passes can read and write; null when it cannot be made.
		static nvrhi::TextureHandle CreateCube(nvrhi::IDevice* device, uint32_t size, uint32_t mips, const char* name);
		// Fills a cube's mip levels from the first one, averaging alpha too.
		void Downsample(nvrhi::ICommandList* commands, nvrhi::ITexture* cube) const;
		// GGX-prefilters `cube`, which has all its mip levels, into those of `output`: from roughness 0 to 1.
		void Prefilter(nvrhi::ICommandList* commands, nvrhi::ITexture* cube, nvrhi::ITexture* output) const;

	private:
		void Dispatch(nvrhi::ICommandList* commands, nvrhi::IComputePipeline* pipeline, const nvrhi::BindingSetItem& input, nvrhi::ITexture* output, uint32_t mip, float roughness, float resolution) const;

		nvrhi::IDevice* m_Device = nullptr;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::SamplerHandle m_Sampler;
		nvrhi::ComputePipelineHandle m_Downsample, m_Prefilter;
	};

}
