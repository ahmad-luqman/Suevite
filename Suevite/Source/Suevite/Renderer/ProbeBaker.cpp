#include "Suevite/Renderer/ProbeBaker.h"

#include "Suevite/Animation/PropertyAnimation.h"
#include "Suevite/Asset/AssetManager.h"
#include "Suevite/Asset/IrradianceProbes.h"
#include "Suevite/Asset/ReflectionCubemap.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Core/JobSystem.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Renderer/DebugDraw.h"
#include "Suevite/Renderer/IrradianceVolumes.h"
#include "Suevite/Renderer/ReflectionBaker.h"
#include "Suevite/Renderer/ReflectionProbes.h"
#include "Suevite/Renderer/SceneRenderer.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <unordered_set>

namespace Suevite {

	namespace {

		using namespace ProbeCapture;

		// Distances are blurred over the directions around each texel by this power of the cosine.
		constexpr float DistanceSharpness = 50.0f;
		// A probe that sees this much of the inside of things is inside one.
		constexpr float MaxInsideShare = 0.25f;
		// The inside of a surface counts as this much closer, so that a probe behind a wall does not light its front.
		constexpr float InsideDistanceScale = 0.2f;
		constexpr float MaxHalfValue = 65504.0f;

		// Probes pictured before the GPU's work is waited for and read back.
		constexpr uint32_t ProbesPerBatch = 16;
		// How often reflection probes are pictured: each time but the first, they see each other's reflections.
		constexpr uint32_t ReflectionPasses = 2;

		// How much of each sample each texel takes. The same for every probe, as probes picture their volume's own space.
		struct ProjectionWeights
		{
			std::vector<float> Irradiance; // [texel][sample], each texel's adding up to 1.
			std::vector<float> Distance;
			std::vector<float> SolidAngles; // Adding up to 1.
			std::vector<float> RayLengths;
		};

		ProjectionWeights ComputeWeights()
		{
			ProjectionWeights weights;
			std::vector<glm::vec3> directions;
			float sphere = 0.0f;
			for (uint32_t face = 0; face < FaceCount; face++)
				for (uint32_t y = 0; y < FaceSize; y++)
					for (uint32_t x = 0; x < FaceSize; x++)
					{
						const glm::vec3 ray = PixelRay(face, x, y);
						const float length = glm::length(ray);
						weights.RayLengths.push_back(length);
						directions.push_back(ray / length);
						weights.SolidAngles.push_back(1.0f / (length * length * length));
						sphere += weights.SolidAngles.back();
					}
			for (float& angle : weights.SolidAngles)
				angle /= sphere;
			const auto fill = [&](uint32_t texels, std::vector<float>& out, auto&& lobe) {
				out.resize(size_t{ texels } * texels * SampleCount);
				for (uint32_t texel = 0; texel < texels * texels; texel++)
				{
					const glm::vec3 direction = Octahedral::TexelDirection(texel % texels, texel / texels, texels);
					float* row = &out[size_t{ texel } * SampleCount];
					float sum = 0.0f;
					for (uint32_t i = 0; i < SampleCount; i++)
					{
						row[i] = lobe(std::max(glm::dot(direction, directions[i]), 0.0f)) * weights.SolidAngles[i];
						sum += row[i];
					}
					for (uint32_t i = 0; i < SampleCount; i++)
						row[i] /= sum;
				}
			};
			fill(IrradianceProbes::IrradianceTexels, weights.Irradiance, [](float cosine) { return cosine; });
			fill(IrradianceProbes::DistanceTexels, weights.Distance, [](float cosine) { return std::pow(cosine, DistanceSharpness); });
			return weights;
		}

		const ProjectionWeights& GetWeights()
		{
			static const ProjectionWeights s_Weights = ComputeWeights();
			return s_Weights;
		}

		// Moves on its own while the game runs, so its light would stay behind. What timelines animate, PrepareBakeScene finds.
		bool IsMoving(Entity entity)
		{
			const auto* body = entity.TryGetComponent<RigidBodyComponent>();
			return (body && body->Type != RigidBodyType::Static) || entity.HasComponent<CharacterControllerComponent>() || entity.HasComponent<AnimatorComponent>() || entity.HasComponent<BoneAttachmentComponent>() || entity.HasComponent<NavAgentComponent>();
		}

		// The pictures of a batch of probes, one below the other: nvrhi places copies into staging textures wrongly unless they
		// start at the left edge (it takes the column for a byte offset).
		class CaptureReadback
		{
		public:
			bool Initialize(nvrhi::IDevice* device, nvrhi::ITexture* color, nvrhi::ITexture* depth)
			{
				m_Device = device;
				nvrhi::TextureDesc desc;
				desc.width = FaceSize;
				desc.height = FaceSize * FaceCount * ProbesPerBatch;
				desc.debugName = "ProbeReadback";
				desc.format = color->getDesc().format;
				SV_CORE_ASSERT(desc.format == nvrhi::Format::RGBA16_FLOAT && depth->getDesc().format == nvrhi::Format::D32, "what Read decodes");
				m_Color = device->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
				desc.format = depth->getDesc().format;
				m_Depth = device->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
				m_Commands = device->createCommandList();
				return m_Color && m_Depth && m_Commands;
			}

			void Copy(nvrhi::ITexture* color, nvrhi::ITexture* depth, uint32_t probe, uint32_t face)
			{
				nvrhi::TextureSlice from, to;
				from.width = from.height = to.width = to.height = FaceSize;
				from.depth = to.depth = 1;
				to.y = (probe * FaceCount + face) * FaceSize;
				m_Commands->open();
				m_Commands->copyTexture(m_Color, to, color, from);
				m_Commands->copyTexture(m_Depth, to, depth, from);
				m_Commands->close();
				m_Device->executeCommandList(m_Commands);
			}

			// Waits for the copies. `use` gets the mapped rows, which end with it.
			template<typename Use>
			bool Read(const Use& use)
			{
				if (!m_Device->waitForIdle())
					return false;
				m_Device->runGarbageCollection();
				size_t colorPitch = 0, depthPitch = 0;
				const auto* color = static_cast<const uint8_t*>(m_Device->mapStagingTexture(m_Color, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &colorPitch));
				const auto* depth = static_cast<const uint8_t*>(m_Device->mapStagingTexture(m_Depth, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &depthPitch));
				const auto decode = [&](uint32_t probe, std::vector<Sample>& samples) {
					const std::vector<float>& lengths = GetWeights().RayLengths;
					samples.resize(SampleCount);
					for (uint32_t i = 0; i < SampleCount; i++)
					{
						const size_t x = i % FaceSize, y = size_t{ probe } * FaceCount * FaceSize + i / FaceSize;
						std::array<uint16_t, 4> texel{};
						float place = 1.0f;
						std::memcpy(texel.data(), color + y * colorPitch + x * sizeof(texel), sizeof(texel));
						std::memcpy(&place, depth + y * depthPitch + x * sizeof(place), sizeof(place));
						Sample& sample = samples[i];
						sample.Radiance = { glm::unpackHalf1x16(texel[0]), glm::unpackHalf1x16(texel[1]), glm::unpackHalf1x16(texel[2]) };
						sample.Inside = glm::unpackHalf1x16(texel[3]) < 0.5f;
						sample.Distance = place >= 1.0f ? std::numeric_limits<float>::infinity() : NearClip * FarClip / (FarClip - place * (FarClip - NearClip)) * lengths[i];
					}
				};
				const bool used = color && depth && use(decode);
				if (color)
					m_Device->unmapStagingTexture(m_Color);
				if (depth)
					m_Device->unmapStagingTexture(m_Depth);
				return used;
			}

		private:
			nvrhi::IDevice* m_Device = nullptr;
			nvrhi::StagingTextureHandle m_Color, m_Depth;
			nvrhi::CommandListHandle m_Commands;
		};

		struct VolumeBake
		{
			UUID Entity = 0;
			glm::mat4 Frame = glm::mat4(1.0f);
			ProbeGrid Grid{};
			Ref<const IrradianceProbes> Probes;
		};

		std::optional<std::vector<VolumeBake>> CollectVolumes(Scene& scene, std::string& outError)
		{
			std::vector<VolumeBake> volumes;
			for (Entity entity : scene.GetAllEntitiesOrdered())
			{
				const auto* volume = entity.TryGetComponent<IrradianceVolumeComponent>();
				if (!volume || !volume->Enabled)
					continue;
				const auto fail = [&](const std::string& problem) {
					outError = fmt::format("the IrradianceVolume of '{}' {}", entity.GetName(), problem);
					return std::nullopt;
				};
				if (const std::string problem = ValidateIrradianceVolume(*volume); !problem.empty())
					return fail("is invalid: " + problem);
				const glm::mat4 world = scene.GetWorldTransform(entity);
				const auto frame = GetVolumeFrame(world);
				if (!frame)
					return fail("has no size: its entity's scale is zero");
				VolumeBake& bake = volumes.emplace_back(VolumeBake{ entity.GetUUID(), *frame, GetProbeGrid(*volume, world), nullptr });
				if (const std::string problem = IrradianceProbes::ValidateGrid(bake.Grid.Counts, bake.Grid.Size); !problem.empty())
					return fail("has " + problem + ": raise Spacing or split the volume");
				// The first bounce is lit by lights and the sky alone.
				IrradianceProbes dark;
				dark.Counts = bake.Grid.Counts;
				dark.Size = bake.Grid.Size;
				dark.Allocate();
				bake.Probes = CreateRef<const IrradianceProbes>(std::move(dark));
			}
			return volumes;
		}

		struct ReflectionBake
		{
			UUID Entity = 0;
			glm::mat4 Frame = glm::mat4(1.0f);
			glm::vec3 Position = glm::vec3(0.0f);
			Ref<const ReflectionCubemap> Cubemap;
		};

		std::optional<std::vector<ReflectionBake>> CollectReflections(Scene& scene, std::string& outError)
		{
			std::vector<ReflectionBake> probes;
			for (Entity entity : scene.GetAllEntitiesOrdered())
			{
				const auto* probe = entity.TryGetComponent<ReflectionProbeComponent>();
				if (!probe || !probe->Enabled)
					continue;
				const auto fail = [&](const std::string& problem) {
					outError = fmt::format("the ReflectionProbe of '{}' {}", entity.GetName(), problem);
					return std::nullopt;
				};
				if (const std::string problem = ValidateReflectionProbe(*probe); !problem.empty())
					return fail("is invalid: " + problem);
				const glm::mat4 world = scene.GetWorldTransform(entity);
				const auto frame = GetVolumeFrame(world);
				if (!frame)
					return fail("has no size: its entity's scale is zero");
				const glm::vec3 position = GetCapturePosition(*probe, world);
				if (glm::any(glm::greaterThan(glm::abs(position), glm::vec3(ReflectionCubemap::MaxDistance))))
					return fail(fmt::format("is pictured more than {} m from its middle: its entity's scale is too large", ReflectionCubemap::MaxDistance));
				probes.push_back({ entity.GetUUID(), *frame, position, nullptr });
			}
			return probes;
		}

		// One bounce of one volume.
		Ref<const IrradianceProbes> BakeVolume(SceneRenderer& renderer, CaptureReadback& readback, Scene& scene, const VolumeBake& volume, std::string& outError)
		{
			IrradianceProbes probes;
			probes.Counts = volume.Grid.Counts;
			probes.Size = volume.Grid.Size;
			probes.Allocate();
			const glm::mat4 projection = glm::perspective(glm::half_pi<float>(), 1.0f, NearClip, FarClip);
			const uint32_t count = probes.GetProbeCount();
			for (uint32_t first = 0; first < count; first += ProbesPerBatch)
			{
				const uint32_t batch = std::min(ProbesPerBatch, count - first);
				for (uint32_t i = 0; i < batch * FaceCount; i++)
				{
					const uint32_t probe = first + i / FaceCount;
					const glm::mat3 axes = glm::mat3(volume.Frame) * FaceAxes(i % FaceCount);
					RenderCamera camera;
					camera.Position = glm::vec3(volume.Frame * glm::vec4(probes.GetPosition(probe) - probes.Size * 0.5f, 1.0f));
					camera.View = glm::lookAt(camera.Position, camera.Position + axes[2], axes[1]);
					camera.Projection = projection;
					camera.Near = NearClip;
					camera.Far = FarClip;
					renderer.Render(scene, camera, 0.0f);
					if (renderer.GetStatistics().Failed)
					{
						outError = "a picture from a probe failed to render (see the log)";
						return nullptr;
					}
					readback.Copy(renderer.GetSceneColorTexture(), renderer.GetDepthTexture(), i / FaceCount, i % FaceCount);
				}
				const bool projected = readback.Read([&](const auto& decode) {
					return JobSystem::Get().ParallelFor(batch, 1, [&](uint32_t begin, uint32_t end) {
						std::vector<Sample> samples;
						for (uint32_t i = begin; i < end; i++)
						{
							decode(i, samples);
							Project(samples, probes, first + i);
						}
					});
				});
				if (!projected)
				{
					outError = "the pictures from the probes could not be read back (see the log)";
					return nullptr;
				}
			}
			FillInvalid(probes);
			return CreateRef<const IrradianceProbes>(std::move(probes));
		}

	}

	namespace ProbeCapture {

		glm::mat3 FaceAxes(uint32_t face)
		{
			SV_CORE_ASSERT(face < FaceCount, "a cube has six faces");
			glm::vec3 forward(0.0f);
			forward[static_cast<glm::length_t>(face / 2)] = face % 2 == 0 ? 1.0f : -1.0f;
			const glm::vec3 up = face / 2 == 1 ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
			return { glm::cross(forward, up), up, forward };
		}

		glm::vec3 PixelRay(uint32_t face, uint32_t x, uint32_t y)
		{
			const glm::vec2 place = (glm::vec2(x, y) + 0.5f) / static_cast<float>(FaceSize) * 2.0f - 1.0f;
			return FaceAxes(face) * glm::vec3(place.x, -place.y, 1.0f);
		}

		void Project(std::span<const Sample> samples, IrradianceProbes& probes, uint32_t probe)
		{
			SV_CORE_ASSERT(samples.size() == SampleCount && probe < probes.GetProbeCount(), "every pixel of a probe that exists");
			const ProjectionWeights& weights = GetWeights();
			const float limit = probes.GetDistanceLimit();
			std::vector<glm::vec3> radiance(SampleCount);
			std::vector<float> distances(SampleCount);
			float inside = 0.0f;
			for (uint32_t i = 0; i < SampleCount; i++)
			{
				const Sample& sample = samples[i];
				// A material may shine without limit or not be a number; one pixel of that must not spoil the probe.
				for (glm::length_t channel = 0; channel < 3; channel++)
					radiance[i][channel] = std::isfinite(sample.Radiance[channel]) ? std::clamp(sample.Radiance[channel], 0.0f, MaxHalfValue) : 0.0f;
				distances[i] = std::min(sample.Inside ? sample.Distance * InsideDistanceScale : sample.Distance, limit) / limit;
				inside += sample.Inside ? weights.SolidAngles[i] : 0.0f;
			}
			probes.Valid[probe] = inside <= MaxInsideShare ? 1 : 0;

			uint16_t* irradiance = &probes.Irradiance[size_t{ probe } * IrradianceProbes::IrradianceValues];
			for (size_t texel = 0; texel < IrradianceProbes::IrradianceValues / 3; texel++)
			{
				const float* row = &weights.Irradiance[texel * SampleCount];
				glm::vec3 sum(0.0f);
				for (uint32_t i = 0; i < SampleCount; i++)
					sum += radiance[i] * row[i];
				for (glm::length_t channel = 0; channel < 3; channel++)
					*irradiance++ = glm::packHalf1x16(std::min(sum[channel], MaxHalfValue));
			}
			uint16_t* distance = &probes.Distance[size_t{ probe } * IrradianceProbes::DistanceValues];
			for (size_t texel = 0; texel < IrradianceProbes::DistanceValues / 2; texel++)
			{
				const float* row = &weights.Distance[texel * SampleCount];
				float mean = 0.0f, square = 0.0f;
				for (uint32_t i = 0; i < SampleCount; i++)
				{
					mean += distances[i] * row[i];
					square += distances[i] * distances[i] * row[i];
				}
				*distance++ = static_cast<uint16_t>(std::lround(std::clamp(mean, 0.0f, 1.0f) * 65535.0f));
				*distance++ = static_cast<uint16_t>(std::lround(std::clamp(square, 0.0f, 1.0f) * 65535.0f));
			}
		}

		void FillInvalid(IrradianceProbes& probes)
		{
			std::vector<uint8_t> filled = probes.Valid;
			const std::array<uint32_t, 3> strides{ 1, probes.Counts.x, probes.Counts.x * probes.Counts.y };
			while (true)
			{
				// Each round reads only what earlier ones filled, so the order of probes does not matter.
				std::vector<uint32_t> round;
				for (uint32_t probe = 0; probe < probes.GetProbeCount(); probe++)
				{
					if (filled[probe])
						continue;
					std::array<float, IrradianceProbes::IrradianceValues> sum{};
					uint32_t neighbors = 0;
					for (glm::length_t axis = 0; axis < 3; axis++)
					{
						const uint32_t stride = strides[static_cast<size_t>(axis)];
						const uint32_t place = probe / stride % probes.Counts[axis];
						for (const bool forward : { false, true })
						{
							if (forward ? place + 1 == probes.Counts[axis] : place == 0)
								continue;
							const uint32_t neighbor = forward ? probe + stride : probe - stride;
							if (!filled[neighbor])
								continue;
							neighbors++;
							for (uint32_t i = 0; i < IrradianceProbes::IrradianceValues; i++)
								sum[i] += glm::unpackHalf1x16(probes.Irradiance[size_t{ neighbor } * IrradianceProbes::IrradianceValues + i]);
						}
					}
					if (neighbors == 0)
						continue;
					for (uint32_t i = 0; i < IrradianceProbes::IrradianceValues; i++)
						probes.Irradiance[size_t{ probe } * IrradianceProbes::IrradianceValues + i] = glm::packHalf1x16(sum[i] / static_cast<float>(neighbors));
					// Its own distances are to the inside of what it is in.
					std::fill_n(&probes.Distance[size_t{ probe } * IrradianceProbes::DistanceValues], IrradianceProbes::DistanceValues, uint16_t{ UINT16_MAX });
					round.push_back(probe);
				}
				if (round.empty())
					return;
				for (const uint32_t probe : round)
					filled[probe] = 1;
			}
		}

	}

	uint32_t PrepareBakeScene(Scene& scene)
	{
		auto& registry = scene.GetRegistry();
		registry.clear<FogComponent, PostProcessComponent, ParticleEmitterComponent>();
		// What a volume or probe hangs from does not move as seen from it.
		const std::vector<Entity> entities = scene.GetAllEntitiesOrdered();
		std::unordered_set<UUID> carriers;
		for (Entity entity : entities)
			if (entity.HasComponent<IrradianceVolumeComponent>() || entity.HasComponent<ReflectionProbeComponent>())
				for (Entity carrier = entity; carrier && carriers.insert(carrier.GetUUID()).second;)
					carrier = carrier.GetParent();
		// A timeline may animate other entities, and not the one that holds it.
		std::unordered_set<UUID> animated;
		for (Entity entity : entities)
			if (const auto* animation = entity.TryGetComponent<PropertyAnimationComponent>())
				for (const PropertyAnimationTrack& track : animation->Tracks)
					if (Entity target = PropertyAnimation::ResolveTarget(entity, track.Target))
						animated.insert(target.GetUUID());
		std::vector<UUID> moving;
		for (Entity entity : entities)
			if ((IsMoving(entity) || animated.contains(entity.GetUUID())) && !carriers.contains(entity.GetUUID()))
				moving.push_back(entity.GetUUID());
		for (const UUID id : moving)
			// Gone already with a parent that moves too.
			if (Entity entity = scene.GetEntityByUUID(id))
				scene.DestroyEntity(entity);
		return static_cast<uint32_t>(entities.size() - scene.GetAllEntitiesOrdered().size());
	}

	static bool BakeVolumes(nvrhi::IDevice* device, SceneRenderer& renderer, Scene& scene, std::vector<VolumeBake>& volumes, uint32_t bounces, std::string& outError)
	{
		renderer.SetViewportSize(FaceSize, FaceSize);
		CaptureReadback readback;
		if (!renderer.GetSceneColorTexture() || !renderer.GetDepthTexture() || !readback.Initialize(device, renderer.GetSceneColorTexture(), renderer.GetDepthTexture()))
		{
			outError = "the textures for the pictures from the probes could not be created (see the log)";
			return false;
		}
		for (uint32_t bounce = 0; bounce < bounces; bounce++)
		{
			std::vector<Ref<const IrradianceProbes>> lit;
			for (const VolumeBake& volume : volumes)
			{
				lit.push_back(BakeVolume(renderer, readback, scene, volume, outError));
				if (!lit.back())
					return false;
			}
			// All at once: light goes from one volume into another as it does within one.
			for (size_t i = 0; i < lit.size(); i++)
				volumes[i].Probes = std::move(lit[i]);
		}
		return true;
	}

	static bool BakeReflections(nvrhi::IDevice* device, SceneRenderer& renderer, Scene& scene, std::vector<ReflectionBake>& probes, std::string& outError)
	{
		renderer.SetViewportSize(ReflectionBaker::PictureSize, ReflectionBaker::PictureSize);
		ReflectionBaker baker;
		if (!renderer.GetSceneColorTexture() || !baker.Initialize(device))
		{
			outError = "what pictures the reflection probes could not be created (see the log)";
			return false;
		}
		for (uint32_t pass = 0; pass < ReflectionPasses; pass++)
		{
			std::vector<Ref<const ReflectionCubemap>> pictured;
			for (const ReflectionBake& probe : probes)
			{
				pictured.push_back(baker.Bake(renderer, scene, probe.Frame, probe.Position, outError));
				if (!pictured.back())
					return false;
			}
			for (size_t i = 0; i < pictured.size(); i++)
				probes[i].Cubemap = std::move(pictured[i]);
		}
		return true;
	}

	std::optional<BakedLighting> BakeLighting(nvrhi::IDevice* device, const Ref<Scene>& scene, const ProbeBakeSettings& settings, std::string& outError)
	{
		if (settings.Bounces < 1 || settings.Bounces > ProbeBakeSettings::MaxBounces)
		{
			outError = fmt::format("{} bounces; it takes 1 to {}", settings.Bounces, ProbeBakeSettings::MaxBounces);
			return std::nullopt;
		}
		const Ref<Scene> copy = Scene::Copy(scene);
		PrepareBakeScene(*copy);
		RendererSettings& rendererSettings = copy->GetRendererSettings();
		rendererSettings.SSAOEnabled = false;
		rendererSettings.DebugView = RendererDebugView::None;
		auto volumes = settings.IrradianceVolumes ? CollectVolumes(*copy, outError) : std::vector<VolumeBake>();
		if (!volumes)
			return std::nullopt;
		auto reflections = settings.ReflectionProbes ? CollectReflections(*copy, outError) : std::vector<ReflectionBake>();
		if (!reflections)
			return std::nullopt;
		if (volumes->empty() && reflections->empty())
		{
			outError = fmt::format("the scene has no enabled {} to bake", !settings.ReflectionProbes ? "IrradianceVolume" : (!settings.IrradianceVolumes ? "ReflectionProbe" : "IrradianceVolume or ReflectionProbe"));
			return std::nullopt;
		}

		// Lines that wait for the host's next frame are not this renderer's.
		const DebugLineStash stash;
		SceneRenderer renderer(device, { .LightCapture = true });
		// Pictures this small hide too little to be worth looking for it.
		renderer.SetOcclusionCulling(false);
		renderer.SetProbesResolver([&](UUID entity, const IrradianceVolumeComponent& component) -> Ref<const IrradianceProbes> {
			if (!settings.IrradianceVolumes)
				return AssetManager::GetIrradianceProbes(component.Probes);
			const auto volume = std::ranges::find(*volumes, entity, &VolumeBake::Entity);
			return volume != volumes->end() ? volume->Probes : nullptr;
		});
		// None until the first pass over them is done, so what the volumes get does not depend on them.
		renderer.SetReflectionResolver([&](UUID entity, const ReflectionProbeComponent&) -> Ref<const ReflectionCubemap> {
			const auto probe = std::ranges::find(*reflections, entity, &ReflectionBake::Entity);
			return probe != reflections->end() ? probe->Cubemap : nullptr;
		});
		if (!renderer.Initialize())
		{
			outError = "the renderer for the pictures from the probes could not start (see the log)";
			return std::nullopt;
		}
		if ((!volumes->empty() && !BakeVolumes(device, renderer, *copy, *volumes, settings.Bounces, outError)) || (!reflections->empty() && !BakeReflections(device, renderer, *copy, *reflections, outError)))
		{
			device->waitForIdle();
			return std::nullopt;
		}
		BakedLighting baked;
		for (VolumeBake& volume : *volumes)
			baked.Volumes.push_back({ volume.Entity, std::move(volume.Probes) });
		for (ReflectionBake& probe : *reflections)
			baked.Reflections.push_back({ probe.Entity, std::move(probe.Cubemap) });
		return baked;
	}

}
