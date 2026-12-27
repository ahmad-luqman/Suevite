#include "Suevite/Renderer/ReflectionBaker.h"

#include "Suevite/Asset/ReflectionCubemap.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Renderer/ProbeBaker.h"
#include "Suevite/Renderer/SceneRenderer.h"
#include "Suevite/Renderer/ShaderUtils.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace Suevite {

	namespace {

		constexpr uint32_t FaceCount = ReflectionCubemap::FaceCount;
		constexpr uint32_t PictureLevels = static_cast<uint32_t>(std::bit_width(ReflectionBaker::PictureSize));

		// FacePush in ProbeFace.comp.
		struct FacePush
		{
			int32_t Face;
		};

		// The readback holds every face of every level, one below the other (nvrhi places copies into staging textures wrongly
		// unless they start at the left edge), then a row for each face of the pictures' last level.
		constexpr uint32_t GetRow(uint32_t mip, uint32_t face)
		{
			uint32_t row = 0;
			for (uint32_t i = 0; i < mip; i++)
				row += ReflectionCubemap::GetMipSize(i) * FaceCount;
			return row + (mip < ReflectionCubemap::MipCount ? ReflectionCubemap::GetMipSize(mip) : 1) * face;
		}

		using Texel = std::array<uint16_t, 4>;

	}

	glm::mat3 ReflectionBaker::FaceAxes(uint32_t face)
	{
		SV_CORE_ASSERT(face < FaceCount, "a cube has six faces");
		glm::vec3 forward(0.0f);
		forward[static_cast<glm::length_t>(face / 2)] = face % 2 == 0 ? 1.0f : -1.0f;
		const glm::vec3 up = face / 2 == 1 ? glm::vec3(0.0f, 0.0f, -forward.y) : glm::vec3(0.0f, 1.0f, 0.0f);
		return { glm::cross(forward, up), up, forward };
	}

	bool ReflectionBaker::Initialize(nvrhi::IDevice* device)
	{
		m_Device = device;
		if (!m_Filter.Initialize(device))
			return false;
		m_Pictures = CubeFilter::CreateCube(device, PictureSize, PictureLevels, "ReflectionPictures");
		m_Filtered = CubeFilter::CreateCube(device, ReflectionCubemap::Size, ReflectionCubemap::MipCount, "ReflectionFiltered");
		nvrhi::TextureDesc readback;
		readback.width = ReflectionCubemap::Size;
		readback.height = GetRow(ReflectionCubemap::MipCount, FaceCount);
		readback.format = nvrhi::Format::RGBA16_FLOAT;
		readback.debugName = "ReflectionReadback";
		m_Readback = device->createStagingTexture(readback, nvrhi::CpuAccessMode::Read);
		m_Commands = device->createCommandList();
		m_Sampler = device->createSampler(nvrhi::SamplerDesc().setAllFilters(false).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
		nvrhi::BindingLayoutDesc layout = MakeLayout(0, nvrhi::ShaderType::Compute);
		layout.bindings = {
			nvrhi::BindingLayoutItem::PushConstants(PushConstantSlot, sizeof(FacePush)),
			nvrhi::BindingLayoutItem::Texture_SRV(0),
			nvrhi::BindingLayoutItem::Sampler(1),
			nvrhi::BindingLayoutItem::Texture_UAV(2),
		};
		m_FaceLayout = device->createBindingLayout(layout);
		if (const nvrhi::ShaderHandle shader = CreateEmbeddedShader(device, "ProbeFace.comp", nvrhi::ShaderType::Compute); shader && m_FaceLayout)
		{
			nvrhi::ComputePipelineDesc desc;
			desc.CS = shader;
			desc.bindingLayouts = { m_FaceLayout };
			m_FacePipeline = device->createComputePipeline(desc);
		}
		return m_Pictures && m_Filtered && m_Readback && m_Commands && m_Sampler && m_FacePipeline;
	}

	Ref<const ReflectionCubemap> ReflectionBaker::Bake(SceneRenderer& renderer, Scene& scene, const glm::mat4& frame, const glm::vec3& position, std::string& outError)
	{
		SV_CORE_ASSERT(renderer.GetViewportWidth() == PictureSize && renderer.GetViewportHeight() == PictureSize, "pictures of the size the faces have");
		const nvrhi::BindingSetHandle faceSet = m_Device->createBindingSet(nvrhi::BindingSetDesc()
																			   .addItem(nvrhi::BindingSetItem::PushConstants(PushConstantSlot, sizeof(FacePush)))
																			   .addItem(nvrhi::BindingSetItem::Texture_SRV(0, renderer.GetSceneColorTexture()))
																			   .addItem(nvrhi::BindingSetItem::Sampler(1, m_Sampler))
																			   .addItem(nvrhi::BindingSetItem::Texture_UAV(2, m_Pictures, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet(0, 1, 0, FaceCount), nvrhi::TextureDimension::Texture2DArray)),
																		   m_FaceLayout);
		if (!faceSet)
		{
			outError = "the pictures of a reflection probe could not be bound (see the log)";
			return nullptr;
		}
		for (uint32_t face = 0; face < FaceCount; face++)
		{
			const glm::mat3 axes = glm::mat3(frame) * FaceAxes(face);
			RenderCamera camera;
			camera.Position = glm::vec3(frame * glm::vec4(position, 1.0f));
			camera.View = glm::lookAt(camera.Position, camera.Position + axes[2], axes[1]);
			camera.Near = ProbeCapture::NearClip;
			camera.Far = ProbeCapture::FarClip;
			camera.Projection = glm::perspective(glm::half_pi<float>(), 1.0f, camera.Near, camera.Far);
			renderer.Render(scene, camera, 0.0f);
			if (renderer.GetStatistics().Failed)
			{
				outError = "a picture of a reflection probe failed to render (see the log)";
				return nullptr;
			}
			m_Commands->open();
			m_Commands->setComputeState(nvrhi::ComputeState().setPipeline(m_FacePipeline).addBindingSet(faceSet));
			const FacePush push{ static_cast<int32_t>(face) };
			m_Commands->setPushConstants(&push, sizeof(push));
			m_Commands->dispatch(PictureSize / 8, PictureSize / 8);
			m_Commands->close();
			m_Device->executeCommandList(m_Commands);
		}
		m_Commands->open();
		m_Filter.Downsample(m_Commands, m_Pictures);
		m_Filter.Prefilter(m_Commands, m_Pictures, m_Filtered);
		const auto copy = [&](nvrhi::ITexture* cube, uint32_t mip, uint32_t face, uint32_t size, uint32_t row) {
			nvrhi::TextureSlice from, to;
			from.mipLevel = mip;
			from.arraySlice = face;
			from.width = from.height = to.width = to.height = size;
			from.depth = to.depth = 1;
			to.y = row;
			m_Commands->copyTexture(m_Readback, to, cube, from);
		};
		for (uint32_t face = 0; face < FaceCount; face++)
		{
			for (uint32_t mip = 0; mip < ReflectionCubemap::MipCount; mip++)
				copy(m_Filtered, mip, face, ReflectionCubemap::GetMipSize(mip), GetRow(mip, face));
			copy(m_Pictures, PictureLevels - 1, face, 1, GetRow(ReflectionCubemap::MipCount, face));
		}
		m_Commands->close();
		m_Device->executeCommandList(m_Commands);
		Ref<const ReflectionCubemap> cubemap = m_Device->waitForIdle() ? Read(position) : nullptr;
		m_Device->runGarbageCollection();
		if (!cubemap)
			outError = "the pictures of a reflection probe could not be read back (see the log)";
		return cubemap;
	}

	Ref<const ReflectionCubemap> ReflectionBaker::Read(const glm::vec3& position) const
	{
		size_t pitch = 0;
		const auto* rows = static_cast<const uint8_t*>(m_Device->mapStagingTexture(m_Readback, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &pitch));
		if (!rows)
			return nullptr;
		const auto read = [&](uint32_t row, uint32_t column) {
			Texel texel{};
			std::memcpy(texel.data(), rows + size_t{ row } * pitch + column * sizeof(texel), sizeof(texel));
			return texel;
		};
		ReflectionCubemap cubemap;
		cubemap.Position = position;
		cubemap.Texels.reserve(ReflectionCubemap::GetTexelCount());
		float seen = 0.0f;
		for (uint32_t mip = 0; mip < ReflectionCubemap::MipCount; mip++)
			for (uint32_t face = 0; face < FaceCount; face++)
				for (uint32_t i = 0; i < ReflectionCubemap::GetMipSize(mip) * ReflectionCubemap::GetMipSize(mip); i++)
				{
					const Texel texel = read(GetRow(mip, face) + i / ReflectionCubemap::GetMipSize(mip), i % ReflectionCubemap::GetMipSize(mip));
					cubemap.Texels.push_back(ReflectionCubemap::PackTexel(texel[0], texel[1], texel[2]));
				}
		for (uint32_t face = 0; face < FaceCount; face++)
			seen += glm::unpackHalf1x16(read(GetRow(ReflectionCubemap::MipCount, face), 0)[3]);
		m_Device->unmapStagingTexture(m_Readback);
		// The inside of things has alpha 0 in light captures.
		cubemap.InsideShare = std::clamp(1.0f - seen / static_cast<float>(FaceCount), 0.0f, 1.0f);
		return CreateRef<const ReflectionCubemap>(std::move(cubemap));
	}

}
