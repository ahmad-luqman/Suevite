#include "Suevite/Renderer/CubeFilter.h"

#include "Suevite/Core/Log.h"
#include "Suevite/Renderer/ShaderUtils.h"

#include <algorithm>

namespace Suevite {

	namespace {

		// PrefilterPush in Prefilter.comp; CubeDownsample.comp has none.
		struct FilterPush
		{
			float Roughness;
			float EnvironmentResolution;
		};

	}

	bool CubeFilter::Initialize(nvrhi::IDevice* device)
	{
		m_Device = device;
		nvrhi::BindingLayoutDesc layout = MakeLayout(0, nvrhi::ShaderType::Compute);
		layout.bindings = {
			nvrhi::BindingLayoutItem::PushConstants(0, sizeof(FilterPush)),
			nvrhi::BindingLayoutItem::Texture_SRV(0),
			nvrhi::BindingLayoutItem::Sampler(1),
			nvrhi::BindingLayoutItem::Texture_UAV(2),
		};
		m_Layout = device->createBindingLayout(layout);
		m_Sampler = device->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
		const nvrhi::ShaderHandle downsample = CreateEmbeddedShader(device, "CubeDownsample.comp", nvrhi::ShaderType::Compute);
		const nvrhi::ShaderHandle prefilter = CreateEmbeddedShader(device, "Prefilter.comp", nvrhi::ShaderType::Compute);
		if (m_Layout && downsample && prefilter)
		{
			nvrhi::ComputePipelineDesc desc;
			desc.bindingLayouts = { m_Layout };
			desc.CS = downsample;
			m_Downsample = device->createComputePipeline(desc);
			desc.CS = prefilter;
			m_Prefilter = device->createComputePipeline(desc);
		}
		if (m_Sampler && m_Downsample && m_Prefilter)
			return true;
		SV_CORE_ERROR("Renderer: failed to create the passes that filter cubemaps");
		return false;
	}

	nvrhi::TextureHandle CubeFilter::CreateCube(nvrhi::IDevice* device, uint32_t size, uint32_t mips, const char* name)
	{
		nvrhi::TextureDesc desc;
		desc.width = size;
		desc.height = size;
		desc.arraySize = 6;
		desc.mipLevels = mips;
		desc.dimension = nvrhi::TextureDimension::TextureCube;
		desc.format = nvrhi::Format::RGBA16_FLOAT;
		desc.isUAV = true;
		desc.debugName = name;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		return device->createTexture(desc);
	}

	void CubeFilter::Dispatch(nvrhi::ICommandList* commands, nvrhi::IComputePipeline* pipeline, const nvrhi::BindingSetItem& input, nvrhi::ITexture* output, uint32_t mip, float roughness, float resolution) const
	{
		const nvrhi::BindingSetHandle set = m_Device->createBindingSet(nvrhi::BindingSetDesc()
																		   .addItem(nvrhi::BindingSetItem::PushConstants(0, sizeof(FilterPush)))
																		   .addItem(input)
																		   .addItem(nvrhi::BindingSetItem::Sampler(1, m_Sampler))
																		   .addItem(nvrhi::BindingSetItem::Texture_UAV(2, output, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet(mip, 1, 0, 6), nvrhi::TextureDimension::Texture2DArray)),
																	   m_Layout);
		commands->setComputeState(nvrhi::ComputeState().setPipeline(pipeline).addBindingSet(set));
		const FilterPush push{ roughness, resolution };
		commands->setPushConstants(&push, sizeof(push));
		const uint32_t groups = (std::max(output->getDesc().width >> mip, 1u) + 7) / 8;
		commands->dispatch(groups, groups, 6);
	}

	void CubeFilter::Downsample(nvrhi::ICommandList* commands, nvrhi::ITexture* cube) const
	{
		for (uint32_t mip = 1; mip < cube->getDesc().mipLevels; mip++)
			Dispatch(commands, m_Downsample, nvrhi::BindingSetItem::Texture_SRV(0, cube, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet(mip - 1, 1, 0, 6), nvrhi::TextureDimension::Texture2DArray), cube, mip, 0.0f, 0.0f);
	}

	void CubeFilter::Prefilter(nvrhi::ICommandList* commands, nvrhi::ITexture* cube, nvrhi::ITexture* output) const
	{
		const uint32_t mips = output->getDesc().mipLevels;
		for (uint32_t mip = 0; mip < mips; mip++)
			Dispatch(commands, m_Prefilter, nvrhi::BindingSetItem::Texture_SRV(0, cube, nvrhi::Format::UNKNOWN, nvrhi::AllSubresources, nvrhi::TextureDimension::TextureCube), output, mip, static_cast<float>(mip) / static_cast<float>(std::max(mips - 1, 1u)), static_cast<float>(cube->getDesc().width));
	}

}
