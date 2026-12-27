#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Renderer/CubeFilter.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <string>

namespace Suevite {

	class Scene;
	class SceneRenderer;
	struct ReflectionCubemap;

	// Pictures a scene in every direction from a point and filters that for each roughness: the pictures of reflection probes.
	class ReflectionBaker
	{
	public:
		// The side of each of the six pictures. Twice the cubemap's, so that its sharpest level is smooth.
		static constexpr uint32_t PictureSize = 512;

		// The camera's axes for a face of a cubemap (+X, -X, +Y, -Y, +Z, -Z): right, up and forward. Its picture is the face
		// mirrored left to right, which ProbeFace.comp undoes.
		static glm::mat3 FaceAxes(uint32_t face);

		bool Initialize(nvrhi::IDevice* device);
		// `renderer` must be one for light captures and have a viewport of PictureSize; `position` is in `frame`. Waits for the
		// GPU. Null, with a reason, when it fails.
		Ref<const ReflectionCubemap> Bake(SceneRenderer& renderer, Scene& scene, const glm::mat4& frame, const glm::vec3& position, std::string& outError);

	private:
		Ref<const ReflectionCubemap> Read(const glm::vec3& position) const;

		nvrhi::IDevice* m_Device = nullptr;
		CubeFilter m_Filter;
		nvrhi::TextureHandle m_Pictures, m_Filtered;
		nvrhi::StagingTextureHandle m_Readback;
		nvrhi::CommandListHandle m_Commands;
		nvrhi::SamplerHandle m_Sampler;
		nvrhi::BindingLayoutHandle m_FaceLayout;
		nvrhi::ComputePipelineHandle m_FacePipeline;
	};

}
