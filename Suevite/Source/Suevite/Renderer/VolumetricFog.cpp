#include "Suevite/Renderer/VolumetricFog.h"

#include "Suevite/Core/Log.h"
#include "Suevite/Renderer/ShaderUtils.h"

#include <glm/glm.hpp>

namespace Suevite {

	namespace {

		// Independent of the resolution, like the light clusters: light in fog is soft, and opacity does not come from the grid.
		constexpr glm::uvec3 HighSize(160, 90, 64);
		constexpr glm::uvec3 LowSize(80, 45, 32);
		constexpr uint32_t LightingGroup = 4;  // FogLighting.comp, per axis
		constexpr uint32_t IntegrateGroup = 8; // FogIntegrate.comp, across; one invocation walks a whole column

		constexpr uint32_t GroupCount(uint32_t size, uint32_t group)
		{
			return (size + group - 1) / group;
		}

	}

	nvrhi::TextureHandle VolumetricFog::CreateVolume(uint32_t width, uint32_t height, uint32_t depth, const char* name)
	{
		nvrhi::TextureDesc desc;
		desc.width = width;
		desc.height = height;
		desc.depth = depth;
		desc.dimension = nvrhi::TextureDimension::Texture3D;
		desc.format = nvrhi::Format::RGBA16_FLOAT;
		desc.isUAV = true;
		desc.debugName = name;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		return m_Device->createTexture(desc);
	}

	bool VolumetricFog::Initialize(nvrhi::IDevice* device, nvrhi::IBindingLayout* frameLayout, nvrhi::IBuffer* viewConstants, nvrhi::ISampler* pointSampler)
	{
		m_Device = device;
		m_ViewConstants = viewConstants;
		m_PointSampler = pointSampler;
		m_Fallback = CreateVolume(1, 1, 1, "FogFallback");

		auto lightingDesc = MakeLayout(1, nvrhi::ShaderType::Compute);
		lightingDesc.bindings = { nvrhi::BindingLayoutItem::Texture_UAV(0) };
		m_LightingLayout = device->createBindingLayout(lightingDesc);
		// Not the frame's set, which holds the volume this pass writes.
		auto integrateDesc = MakeLayout(0, nvrhi::ShaderType::Compute);
		integrateDesc.bindings = {
			nvrhi::BindingLayoutItem::ConstantBuffer(0),
			nvrhi::BindingLayoutItem::Sampler(11),
			nvrhi::BindingLayoutItem::Texture_SRV(16),
			nvrhi::BindingLayoutItem::Texture_UAV(17),
		};
		m_IntegrateLayout = device->createBindingLayout(integrateDesc);
		const nvrhi::ShaderHandle lighting = CreateEmbeddedShader(device, "FogLighting.comp", nvrhi::ShaderType::Compute);
		const nvrhi::ShaderHandle integrate = CreateEmbeddedShader(device, "FogIntegrate.comp", nvrhi::ShaderType::Compute);
		if (m_LightingLayout && m_IntegrateLayout && lighting && integrate)
		{
			nvrhi::ComputePipelineDesc desc;
			desc.CS = lighting;
			desc.bindingLayouts = { frameLayout, m_LightingLayout };
			m_LightingPipeline = device->createComputePipeline(desc);
			desc.CS = integrate;
			desc.bindingLayouts = { m_IntegrateLayout };
			m_IntegratePipeline = device->createComputePipeline(desc);
		}
		if (m_Fallback && m_LightingPipeline && m_IntegratePipeline)
			return true;
		SV_CORE_ERROR("SceneRenderer: failed to create the volumetric fog {}", m_Fallback ? "pipelines" : "fallback texture");
		return false;
	}

	bool VolumetricFog::Prepare(GraphicsQuality quality)
	{
		if (quality == m_Quality && (m_Average || m_Failed))
			return !m_Failed;
		m_Quality = quality;
		m_Failed = false;
		m_LightingSet = m_IntegrateSet = nullptr;
		const glm::uvec3 size = quality == GraphicsQuality::Low ? LowSize : HighSize;
		m_Lighting = CreateVolume(size.x, size.y, size.z, "FogLighting");
		m_Average = CreateVolume(size.x, size.y, size.z, "FogAverage");
		if (m_Lighting && m_Average)
		{
			m_LightingSet = m_Device->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_UAV(0, m_Lighting)), m_LightingLayout);
			m_IntegrateSet = m_Device->createBindingSet(nvrhi::BindingSetDesc()
															.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, m_ViewConstants))
															.addItem(nvrhi::BindingSetItem::Sampler(11, m_PointSampler))
															.addItem(nvrhi::BindingSetItem::Texture_SRV(16, m_Lighting))
															.addItem(nvrhi::BindingSetItem::Texture_UAV(17, m_Average)),
														m_IntegrateLayout);
		}
		if (m_LightingSet && m_IntegrateSet)
			return true;
		SV_CORE_ERROR("SceneRenderer: failed to create the {}x{}x{} volumetric fog {}", size.x, size.y, size.z, m_Lighting && m_Average ? "bindings" : "volumes");
		m_Lighting = m_Average = nullptr;
		m_LightingSet = m_IntegrateSet = nullptr;
		m_Failed = true;
		return false;
	}

	void VolumetricFog::Render(nvrhi::ICommandList* commands, nvrhi::IBindingSet* frameSet)
	{
		const nvrhi::TextureDesc& desc = m_Average->getDesc();
		commands->setComputeState(nvrhi::ComputeState().setPipeline(m_LightingPipeline).addBindingSet(frameSet).addBindingSet(m_LightingSet));
		// The shader reads none, but the frame's layout has the draws' push constants, and nvrhi drops a dispatch without them.
		constexpr glm::uvec2 UnusedPush(0);
		commands->setPushConstants(&UnusedPush, sizeof(UnusedPush));
		commands->dispatch(GroupCount(desc.width, LightingGroup), GroupCount(desc.height, LightingGroup), GroupCount(desc.depth, LightingGroup));
		commands->setComputeState(nvrhi::ComputeState().setPipeline(m_IntegratePipeline).addBindingSet(m_IntegrateSet));
		commands->dispatch(GroupCount(desc.width, IntegrateGroup), GroupCount(desc.height, IntegrateGroup));
	}

}
