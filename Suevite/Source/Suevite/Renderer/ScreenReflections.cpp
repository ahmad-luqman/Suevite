#include "Suevite/Renderer/ScreenReflections.h"

#include "Suevite/Core/Assert.h"
#include "Suevite/Renderer/ShaderUtils.h"
#include "Suevite/Scene/Components.h"

#include <algorithm>
#include <bit>

namespace Suevite {

	namespace {

		// ChainPush in ReflectionChain.comp.
		struct ChainPush
		{
			glm::ivec2 Area;
			glm::ivec2 SourceArea;
			int32_t Level;
		};
		static_assert(sizeof(ChainPush) == 20);

		// The coarsest level's texels are 64 pixels wide.
		constexpr uint32_t MaxLevels = 7;
		constexpr uint32_t ChainGroup = 8;
		constexpr float LowSteps = 40.0f;
		constexpr float HighSteps = 128.0f;

		// How many texels of a level some pixels need.
		constexpr uint32_t LevelSize(uint32_t pixels, uint32_t level)
		{
			return (pixels + (1u << level) - 1) >> level;
		}

	}

	glm::vec4 ScreenReflections::GetConstants(const PostProcessComponent& settings, GraphicsQuality quality)
	{
		return { settings.SSRMaxDistance, settings.SSRThickness, settings.SSRMaxRoughness, quality == GraphicsQuality::Low ? LowSteps : HighSteps };
	}

	bool ScreenReflections::Create(nvrhi::IDevice* device, const Targets& targets, nvrhi::IBuffer* viewConstants, nvrhi::IShader* fullscreen, nvrhi::ISampler* linear, nvrhi::ISampler* point, const char*& outProblem)
	{
		Reset();
		const auto fail = [&](const char* what) {
			Reset();
			outProblem = what;
			return false;
		};
		const nvrhi::TextureDesc& color = targets.Color->getDesc();
		const auto target = [&](nvrhi::Format format, const char* name) {
			nvrhi::TextureDesc desc;
			desc.width = color.width;
			desc.height = color.height;
			desc.format = format;
			desc.isRenderTarget = true;
			desc.debugName = name;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.setClearValue(nvrhi::Color(0.0f));
			return device->createTexture(desc);
		};
		const uint32_t levels = std::min(static_cast<uint32_t>(std::bit_width(std::min(color.width, color.height))), MaxLevels);
		const auto chain = [&](nvrhi::Format format, const char* name) {
			nvrhi::TextureDesc desc;
			// Whole texels of the coarsest level, so that each level is exactly half of the one before.
			desc.width = LevelSize(color.width, levels - 1) << (levels - 1);
			desc.height = LevelSize(color.height, levels - 1) << (levels - 1);
			desc.mipLevels = levels;
			desc.format = format;
			desc.isUAV = true;
			desc.debugName = name;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			return device->createTexture(desc);
		};
		m_Reflection = target(nvrhi::Format::RGBA16_FLOAT, "SceneReflection");
		m_Specular = target(nvrhi::Format::R10G10B10A2_UNORM, "SceneSpecular");
		m_Light = target(nvrhi::Format::RGBA16_FLOAT, "ReflectionLight");
		m_Radius = target(nvrhi::Format::R16_FLOAT, "ReflectionRadius");
		m_ColorChain = chain(nvrhi::Format::RGBA16_FLOAT, "ReflectionColorChain");
		m_DepthChain = chain(nvrhi::Format::R32_FLOAT, "ReflectionDepthChain");
		if (!m_Reflection || !m_Specular || !m_Light || !m_Radius || !m_ColorChain || !m_DepthChain)
			return fail("textures");
		m_TraceFramebuffer = device->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(m_Light).addColorAttachment(m_Radius));
		m_ColorFramebuffer = device->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(targets.Color));
		if (!m_TraceFramebuffer || !m_ColorFramebuffer)
			return fail("framebuffers");

		nvrhi::BindingLayoutDesc chainLayoutDesc = MakeLayout(0, nvrhi::ShaderType::Compute);
		chainLayoutDesc.bindings = {
			nvrhi::BindingLayoutItem::PushConstants(PushConstantSlot, sizeof(ChainPush)),
			nvrhi::BindingLayoutItem::Texture_SRV(0),
			nvrhi::BindingLayoutItem::Texture_SRV(1),
			nvrhi::BindingLayoutItem::Sampler(2),
			nvrhi::BindingLayoutItem::Texture_UAV(3),
			nvrhi::BindingLayoutItem::Texture_UAV(4),
		};
		const nvrhi::BindingLayoutHandle chainLayout = device->createBindingLayout(chainLayoutDesc);
		nvrhi::BindingLayoutDesc traceLayoutDesc = MakeLayout(0, nvrhi::ShaderType::Pixel);
		traceLayoutDesc.bindings = {
			nvrhi::BindingLayoutItem::ConstantBuffer(0),
			nvrhi::BindingLayoutItem::Texture_SRV(4),
			nvrhi::BindingLayoutItem::Texture_SRV(5),
			nvrhi::BindingLayoutItem::Texture_SRV(6),
			nvrhi::BindingLayoutItem::Texture_SRV(7),
			nvrhi::BindingLayoutItem::Sampler(9),
			nvrhi::BindingLayoutItem::Sampler(11),
		};
		const nvrhi::BindingLayoutHandle traceLayout = device->createBindingLayout(traceLayoutDesc);
		nvrhi::BindingLayoutDesc compositeLayoutDesc = traceLayoutDesc;
		compositeLayoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(8));
		compositeLayoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(10));
		compositeLayoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(12));
		const nvrhi::BindingLayoutHandle compositeLayout = device->createBindingLayout(compositeLayoutDesc);
		const nvrhi::ShaderHandle chainShader = CreateEmbeddedShader(device, "ReflectionChain.comp", nvrhi::ShaderType::Compute);
		const nvrhi::ShaderHandle traceShader = CreateEmbeddedShader(device, "ReflectionTrace.frag", nvrhi::ShaderType::Pixel);
		const nvrhi::ShaderHandle compositeShader = CreateEmbeddedShader(device, "ReflectionComposite.frag", nvrhi::ShaderType::Pixel);
		if (!chainLayout || !traceLayout || !compositeLayout || !chainShader || !traceShader || !compositeShader)
			return fail("shaders");
		nvrhi::ComputePipelineDesc chainDesc;
		chainDesc.CS = chainShader;
		chainDesc.bindingLayouts = { chainLayout };
		m_ChainPipeline = device->createComputePipeline(chainDesc);
		m_TracePipeline = CreateFullscreenPipeline(device, fullscreen, traceShader, traceLayout, m_TraceFramebuffer);
		m_CompositePipeline = CreateFullscreenPipeline(device, fullscreen, compositeShader, compositeLayout, m_ColorFramebuffer);
		if (!m_ChainPipeline || !m_TracePipeline || !m_CompositePipeline)
			return fail("pipelines");

		for (uint32_t level = 0; level < levels; level++)
		{
			const nvrhi::TextureSubresourceSet source(level == 0 ? 0 : level - 1, 1, 0, 1);
			const nvrhi::TextureSubresourceSet output(level, 1, 0, 1);
			m_ChainSets.push_back(device->createBindingSet(nvrhi::BindingSetDesc()
															   .addItem(nvrhi::BindingSetItem::PushConstants(PushConstantSlot, sizeof(ChainPush)))
															   .addItem(nvrhi::BindingSetItem::Texture_SRV(0, level == 0 ? targets.Color : m_ColorChain.Get(), nvrhi::Format::UNKNOWN, source))
															   .addItem(nvrhi::BindingSetItem::Texture_SRV(1, level == 0 ? targets.Depth : m_DepthChain.Get(), nvrhi::Format::UNKNOWN, source))
															   .addItem(nvrhi::BindingSetItem::Sampler(2, point))
															   .addItem(nvrhi::BindingSetItem::Texture_UAV(3, m_ColorChain, nvrhi::Format::UNKNOWN, output))
															   .addItem(nvrhi::BindingSetItem::Texture_UAV(4, m_DepthChain, nvrhi::Format::UNKNOWN, output)),
														   chainLayout));
			if (!m_ChainSets.back())
				return fail("bindings");
		}
		nvrhi::BindingSetDesc traceDesc;
		traceDesc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, viewConstants))
			.addItem(nvrhi::BindingSetItem::Texture_SRV(4, m_ColorChain))
			.addItem(nvrhi::BindingSetItem::Texture_SRV(5, m_DepthChain))
			.addItem(nvrhi::BindingSetItem::Texture_SRV(6, targets.Normals))
			.addItem(nvrhi::BindingSetItem::Texture_SRV(7, m_Reflection))
			.addItem(nvrhi::BindingSetItem::Sampler(9, linear))
			.addItem(nvrhi::BindingSetItem::Sampler(11, point));
		m_TraceSet = device->createBindingSet(traceDesc, traceLayout);
		nvrhi::BindingSetDesc compositeDesc = traceDesc;
		compositeDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(8, m_Specular))
			.addItem(nvrhi::BindingSetItem::Texture_SRV(10, m_Light))
			.addItem(nvrhi::BindingSetItem::Texture_SRV(12, m_Radius));
		m_CompositeSet = device->createBindingSet(compositeDesc, compositeLayout);
		return m_TraceSet && m_CompositeSet ? true : fail("bindings");
	}

	void ScreenReflections::Render(nvrhi::ICommandList* commands, glm::uvec2 area)
	{
		SV_CORE_ASSERT(m_CompositeSet, "Create must succeed first");
		for (uint32_t level = 0; level < m_ChainSets.size(); level++)
		{
			const uint32_t source = level == 0 ? 0 : level - 1;
			const glm::uvec2 size(LevelSize(area.x, level), LevelSize(area.y, level));
			const ChainPush push{ size, { LevelSize(area.x, source), LevelSize(area.y, source) }, static_cast<int32_t>(level) };
			commands->setComputeState(nvrhi::ComputeState().setPipeline(m_ChainPipeline).addBindingSet(m_ChainSets[level]));
			commands->setPushConstants(&push, sizeof(push));
			commands->dispatch((size.x + ChainGroup - 1) / ChainGroup, (size.y + ChainGroup - 1) / ChainGroup);
		}
		const nvrhi::Viewport viewport(static_cast<float>(area.x), static_cast<float>(area.y));
		DrawFullscreen(commands, m_TracePipeline, m_TraceFramebuffer, m_TraceSet, viewport);
		DrawFullscreen(commands, m_CompositePipeline, m_ColorFramebuffer, m_CompositeSet, viewport);
	}

}
