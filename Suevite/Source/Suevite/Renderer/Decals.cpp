#include "Suevite/Renderer/Decals.h"

#include "Suevite/Core/JobSystem.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Renderer/IrradianceVolumes.h"
#include "Suevite/Renderer/RenderMath.h"
#include "Suevite/Scene/Components.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <ranges>
#include <utility>

namespace Suevite {

	namespace {
		// It fades over this last part of MaxAngle and of DrawDistance.
		constexpr float AngleFadePart = 0.25f;
		constexpr float DistanceFadePart = 0.2f;

		const std::array<float, 256>& ToLinear()
		{
			static const std::array<float, 256> s_Table = []() {
				std::array<float, 256> table{};
				for (size_t i = 0; i < table.size(); i++)
				{
					const float value = static_cast<float>(i) / 255.0f;
					table[i] = value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
				}
				return table;
			}();
			return s_Table;
		}

		uint8_t ToByte(float value, bool srgb)
		{
			value = std::clamp(value, 0.0f, 1.0f);
			if (srgb)
				value = value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
			return static_cast<uint8_t>(std::lround(value * 255.0f));
		}

		// What each of `size` texels takes from a line of `from` texels: a tent as wide as the larger of the two.
		struct TexelWeights
		{
			uint32_t First = 0;
			std::vector<float> Weights;
		};
		std::vector<TexelWeights> BuildWeights(uint32_t from, uint32_t size)
		{
			const float scale = static_cast<float>(from) / static_cast<float>(size);
			const float support = std::max(scale, 1.0f);
			std::vector<TexelWeights> texels(size);
			for (uint32_t i = 0; i < size; i++)
			{
				const float center = (static_cast<float>(i) + 0.5f) * scale - 0.5f;
				const int first = static_cast<int>(std::ceil(center - support)), last = static_cast<int>(std::floor(center + support));
				TexelWeights& texel = texels[i];
				texel.First = static_cast<uint32_t>(std::clamp(first, 0, static_cast<int>(from) - 1));
				texel.Weights.resize(static_cast<uint32_t>(std::clamp(last, 0, static_cast<int>(from) - 1)) - texel.First + 1);
				float sum = 0.0f;
				for (int at = first; at <= last; at++)
				{
					const float weight = std::max(1.0f - std::abs(static_cast<float>(at) - center) / support, 0.0f);
					// Past the picture's edge is its edge.
					texel.Weights[static_cast<uint32_t>(std::clamp(at, 0, static_cast<int>(from) - 1)) - texel.First] += weight;
					sum += weight;
				}
				for (float& weight : texel.Weights)
					weight /= sum;
			}
			return texels;
		}
	}

	std::string ValidateDecal(const DecalComponent& decal)
	{
		struct Range
		{
			const char* Name;
			float Value, Min, Max;
		};
		const Range ranges[] = {
			{ "Size", decal.Size.x, DecalComponent::MinSize, DecalComponent::MaxSize },
			{ "Size", decal.Size.y, DecalComponent::MinSize, DecalComponent::MaxSize },
			{ "Size", decal.Size.z, DecalComponent::MinSize, DecalComponent::MaxSize },
			{ "AlbedoColor", decal.AlbedoColor.x, 0.0f, 1.0f },
			{ "AlbedoColor", decal.AlbedoColor.y, 0.0f, 1.0f },
			{ "AlbedoColor", decal.AlbedoColor.z, 0.0f, 1.0f },
			{ "Opacity", decal.Opacity, 0.0f, 1.0f },
			{ "Metallic", decal.Metallic, 0.0f, 1.0f },
			{ "Roughness", decal.Roughness, 0.0f, 1.0f },
			{ "EmissiveColor", decal.EmissiveColor.x, 0.0f, DecalComponent::MaxEmission },
			{ "EmissiveColor", decal.EmissiveColor.y, 0.0f, DecalComponent::MaxEmission },
			{ "EmissiveColor", decal.EmissiveColor.z, 0.0f, DecalComponent::MaxEmission },
			{ "EmissiveIntensity", decal.EmissiveIntensity, 0.0f, DecalComponent::MaxEmission },
			{ "AlbedoStrength", decal.AlbedoStrength, 0.0f, 1.0f },
			{ "NormalStrength", decal.NormalStrength, 0.0f, 1.0f },
			{ "SurfaceStrength", decal.SurfaceStrength, 0.0f, 1.0f },
			{ "MaxAngle", decal.MaxAngle, 1.0f, 90.0f },
			{ "DrawDistance", decal.DrawDistance, 0.0f, DecalComponent::MaxDrawDistance },
		};
		const auto invalid = std::ranges::find_if(ranges, [](const Range& range) { return !std::isfinite(range.Value) || range.Value < range.Min || range.Value > range.Max; });
		if (invalid != std::end(ranges))
			return fmt::format("{} {} must be in [{}, {}]", invalid->Name, invalid->Value, invalid->Min, invalid->Max);
		return {};
	}

	AABB PlacedDecal::GetBounds() const
	{
		const glm::vec3 extents = glm::abs(glm::vec3(Data.Axes[0])) + glm::abs(glm::vec3(Data.Axes[1])) + glm::abs(glm::vec3(Data.Axes[2]));
		return { glm::vec3(Data.Center) - extents, glm::vec3(Data.Center) + extents };
	}

	std::vector<PlacedDecal> CollectDecals(Scene& scene, const DecalTextureResolver& resolve)
	{
		std::vector<PlacedDecal> decals;
		for (const entt::entity handle : scene.GetAllEntitiesWith<DecalComponent>())
		{
			Entity entity(handle, &scene);
			const auto& component = entity.GetComponent<DecalComponent>();
			if (!component.Enabled || component.Opacity <= 0.0f || !ValidateDecal(component).empty())
				continue;
			const glm::mat4 world = scene.GetWorldTransform(entity);
			const auto placement = GetVolumeFrame(world);
			if (!placement)
				continue;
			const glm::mat4& frame = *placement;
			const auto map = [&](const std::string& key) { return key.empty() ? nullptr : resolve(key); };
			PlacedDecal decal;
			decal.Albedo = map(component.AlbedoMap);
			decal.Normal = map(component.NormalMap);
			decal.MetallicRoughness = map(component.MetallicRoughnessMap);
			decal.Emissive = map(component.EmissiveMap);
			if (!component.AlbedoMap.empty() && !decal.Albedo)
				continue;
			decal.Entity = entity.GetUUID();
			decal.Priority = component.Priority;
			decal.DrawDistance = component.DrawDistance;
			GpuDecal& data = decal.Data;
			data.Center = frame[3];
			bool degenerate = false;
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				const float half = component.Size[axis] * glm::length(glm::vec3(world[axis])) * 0.5f;
				const float inverse = 1.0f / (half * half);
				degenerate |= !std::isfinite(half) || !std::isfinite(inverse) || inverse <= 0.0f;
				data.Axes[static_cast<size_t>(axis)] = glm::vec4(glm::vec3(frame[axis]) * half, inverse);
			}
			if (degenerate)
				continue;
			data.Color = glm::vec4(component.AlbedoColor, component.Opacity);
			data.Emissive = glm::vec4(component.EmissiveColor * component.EmissiveIntensity, component.AlbedoStrength);
			data.Surface = glm::vec4(component.Metallic, component.Roughness, component.SurfaceStrength, component.NormalStrength);
			const float gone = std::cos(glm::radians(component.MaxAngle)), whole = std::cos(glm::radians(component.MaxAngle * (1.0f - AngleFadePart)));
			data.Angle = glm::vec4(gone, 1.0f / (whole - gone), 0.0f, 0.0f);
			decals.push_back(std::move(decal));
		}
		std::ranges::sort(decals, [](const PlacedDecal& a, const PlacedDecal& b) { return a.Priority != b.Priority ? a.Priority < b.Priority : a.Entity < b.Entity; });
		return decals;
	}

	DecalSelection SelectDecals(std::span<const PlacedDecal> decals, const Frustum& frustum, const glm::vec3& camera, uint32_t limit)
	{
		DecalSelection selection;
		std::vector<float> fades(decals.size(), 0.0f);
		std::vector<float> sizes(decals.size(), 0.0f);
		for (uint32_t i = 0; i < decals.size(); i++)
		{
			const PlacedDecal& decal = decals[i];
			const AABB bounds = decal.GetBounds();
			const float distance = glm::distance(camera, glm::vec3(decal.Data.Center));
			fades[i] = decal.DrawDistance > 0.0f ? std::clamp((decal.DrawDistance - distance) / (decal.DrawDistance * DistanceFadePart), 0.0f, 1.0f) : 1.0f;
			if (fades[i] <= 0.0f || !frustum.Intersects(bounds))
				continue;
			sizes[i] = glm::length(bounds.Max - bounds.Min) / std::max(distance, 1e-3f);
			selection.Selected.push_back(i);
		}
		if (selection.Selected.size() > limit)
		{
			selection.Skipped = static_cast<uint32_t>(selection.Selected.size()) - limit;
			std::ranges::sort(selection.Selected, [&](uint32_t a, uint32_t b) {
				if (decals[a].Priority != decals[b].Priority)
					return decals[a].Priority > decals[b].Priority;
				return sizes[a] != sizes[b] ? sizes[a] > sizes[b] : a < b;
			});
			selection.Selected.resize(limit);
			std::ranges::sort(selection.Selected);
		}
		for (const uint32_t index : selection.Selected)
			selection.Fades.push_back(fades[index]);
		return selection;
	}

	DecalLookup LookUpDecal(const GpuDecal& decal, const glm::vec3& position, const glm::vec3& surfaceNormal)
	{
		const glm::vec3 offset = position - glm::vec3(decal.Center);
		glm::vec3 local;
		for (glm::length_t axis = 0; axis < 3; axis++)
		{
			const glm::vec4& side = decal.Axes[static_cast<size_t>(axis)];
			local[axis] = glm::dot(offset, glm::vec3(side)) * side.w;
		}
		if (glm::any(glm::greaterThan(glm::abs(local), glm::vec3(1.0f))))
			return {};
		const float facing = glm::dot(surfaceNormal, glm::vec3(decal.Axes[2])) * std::sqrt(decal.Axes[2].w);
		return { glm::vec2(local.x, -local.y) * 0.5f + 0.5f, decal.Color.w * std::clamp((facing - decal.Angle.x) * decal.Angle.y, 0.0f, 1.0f) };
	}

	bool DecalIntersects(const std::array<glm::vec4, 6>& planes, const GpuDecal& decal, float relativeTolerance)
	{
		const glm::vec3 center(decal.Center);
		const glm::vec3 x(decal.Axes[0]), y(decal.Axes[1]), z(decal.Axes[2]);
		const float tolerance = relativeTolerance * std::max(1.0f, glm::length(center) + glm::length(x) + glm::length(y) + glm::length(z));
		return std::ranges::all_of(planes, [&](const glm::vec4& plane) {
			const glm::vec3 normal(plane);
			const float reach = std::abs(glm::dot(normal, x)) + std::abs(glm::dot(normal, y)) + std::abs(glm::dot(normal, z));
			return glm::dot(plane, glm::vec4(center, 1.0f)) >= -reach - tolerance;
		});
	}

	uint32_t DecalTextures::GetLayerCount(uint32_t count)
	{
		return std::min(std::bit_ceil(std::max(count, 1u)), MaxLayers);
	}

	static uint64_t GetArrayBytes(uint32_t size, uint32_t layers)
	{
		uint64_t texels = 0;
		for (; size > 0; size /= 2)
			texels += uint64_t{ size } * size;
		return texels * 4 * layers;
	}

	uint32_t DecalTextures::GetLayerSize(uint32_t count, uint32_t largest)
	{
		uint32_t size = std::bit_ceil(std::clamp(largest, 16u, MaxSize));
		while (GetArrayBytes(size, GetLayerCount(count)) > MaxBytes)
			size /= 2;
		return size;
	}

	std::vector<std::vector<uint8_t>> DecalTextures::BuildMips(const TextureSource& source, bool color, uint32_t size, std::string& outError)
	{
		Ref<TextureSource> decoded;
		const TextureSource* pixels = &source;
		if (source.Format == TextureFormat::BC7)
		{
			if (!source.HasValidBC7Layout())
			{
				outError = "its BC7 mip layout is invalid";
				return {};
			}
			// The smallest level that has at least the texels wanted.
			uint32_t mip = 0;
			while (mip + 1 < source.MipOffsets.size() && std::min(source.Width >> (mip + 1), source.Height >> (mip + 1)) >= size)
				mip++;
			decoded = source.DecodeRGBA8(mip, outError);
			if (!decoded)
				return {};
			pixels = decoded.get();
		}
		if (pixels->Format != TextureFormat::RGBA8)
		{
			outError = "HDR images cannot be decals";
			return {};
		}
		if (pixels->Width == 0 || pixels->Height == 0 || pixels->Pixels.size() < size_t{ pixels->Width } * pixels->Height * 4)
		{
			outError = "it has no pixels";
			return {};
		}

		const std::vector<TexelWeights> columns = BuildWeights(pixels->Width, size), rows = BuildWeights(pixels->Height, size);
		std::vector<glm::vec4> level(size_t{ size } * size, glm::vec4(0.0f));
		std::vector<glm::vec4> line(pixels->Width), narrowed(size);
		// Row by row, as a large picture in floats would take a lot of memory. Rows' texels are in order, so few are open at once.
		uint32_t open = 0;
		for (uint32_t y = 0; y < pixels->Height; y++)
		{
			const uint8_t* bytes = pixels->Pixels.data() + size_t{ y } * pixels->Width * 4;
			for (uint32_t x = 0; x < pixels->Width; x++, bytes += 4)
			{
				const float alpha = static_cast<float>(bytes[3]) / 255.0f;
				if (color)
					line[x] = glm::vec4(glm::vec3(ToLinear()[bytes[0]], ToLinear()[bytes[1]], ToLinear()[bytes[2]]) * alpha, alpha);
				else
					line[x] = glm::vec4(static_cast<float>(bytes[0]), static_cast<float>(bytes[1]), static_cast<float>(bytes[2]), 255.0f) / 255.0f;
			}
			for (uint32_t x = 0; x < size; x++)
			{
				narrowed[x] = glm::vec4(0.0f);
				for (size_t i = 0; i < columns[x].Weights.size(); i++)
					narrowed[x] += line[columns[x].First + i] * columns[x].Weights[i];
			}
			while (open < size && rows[open].First + rows[open].Weights.size() <= y)
				open++;
			for (uint32_t row = open; row < size && rows[row].First <= y; row++)
				if (const size_t i = y - rows[row].First; i < rows[row].Weights.size())
					for (uint32_t x = 0; x < size; x++)
						level[size_t{ row } * size + x] += narrowed[x] * rows[row].Weights[i];
		}

		std::vector<std::vector<uint8_t>> mips;
		for (uint32_t side = size;; side /= 2)
		{
			std::vector<uint8_t>& mip = mips.emplace_back(size_t{ side } * side * 4);
			for (size_t i = 0; i < size_t{ side } * side; i++)
				for (glm::length_t channel = 0; channel < 4; channel++)
					mip[i * 4 + static_cast<size_t>(channel)] = ToByte(level[i][channel], color && channel < 3);
			if (side == 1)
				return mips;
			const uint32_t half = side / 2;
			for (uint32_t y = 0; y < half; y++)
				for (uint32_t x = 0; x < half; x++)
				{
					const size_t from = (size_t{ y } * side + x) * 2;
					level[size_t{ y } * half + x] = (level[from] + level[from + 1] + level[from + side] + level[from + side + 1]) * 0.25f;
				}
		}
	}

	float DecalTextures::LayerArray::Find(const Ref<TextureSource>& source) const
	{
		const auto layer = source ? std::ranges::find(Layers, source) : Layers.end();
		return layer == Layers.end() || std::ranges::find(Rejected, source) != Rejected.end() ? -1.0f : static_cast<float>(std::distance(Layers.begin(), layer));
	}

	nvrhi::TextureHandle DecalTextures::CreateArray(uint32_t size, uint32_t mips, uint32_t layers, const LayerArray& array, const char* suffix) const
	{
		nvrhi::TextureDesc desc;
		desc.width = desc.height = size;
		desc.arraySize = layers;
		desc.mipLevels = mips;
		desc.dimension = nvrhi::TextureDimension::Texture2DArray;
		desc.format = array.IsColor ? nvrhi::Format::SRGBA8_UNORM : nvrhi::Format::RGBA8_UNORM;
		desc.debugName = std::string(array.Name) + suffix;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		return m_Device->createTexture(desc);
	}

	bool DecalTextures::Initialize(nvrhi::IDevice* device)
	{
		m_Device = device;
		m_Colors.IsColor = true;
		m_Colors.Name = "DecalColors";
		m_Data.Name = "DecalData";
		m_Colors.Fallback = CreateArray(1, 1, 1, m_Colors, "Fallback");
		m_Data.Fallback = CreateArray(1, 1, 1, m_Data, "Fallback");
		if (m_Colors.Fallback && m_Data.Fallback)
			return true;
		SV_CORE_ERROR("SceneRenderer: failed to create the decals' fallback textures");
		return false;
	}

	bool DecalTextures::Prepare(nvrhi::ICommandList* commands, std::span<const PlacedDecal> decals)
	{
		std::vector<Ref<TextureSource>> colors, data;
		// Those that count most first, in case there are too many.
		for (const PlacedDecal& decal : decals | std::views::reverse)
		{
			for (const Ref<TextureSource>& source : { decal.Albedo, decal.Emissive })
				if (source && std::ranges::find(colors, source) == colors.end())
					colors.push_back(source);
			for (const Ref<TextureSource>& source : { decal.Normal, decal.MetallicRoughness })
				if (source && std::ranges::find(data, source) == data.end())
					data.push_back(source);
		}
		const bool preparedColors = Prepare(commands, m_Colors, std::move(colors));
		return Prepare(commands, m_Data, std::move(data)) && preparedColors;
	}

	bool DecalTextures::Prepare(nvrhi::ICommandList* commands, LayerArray& array, std::vector<Ref<TextureSource>> sources)
	{
		const bool overflows = sources.size() > MaxLayers;
		if (overflows)
		{
			if (!array.ReportedTooMany)
				SV_CORE_WARN("SceneRenderer: the scene's decals use {} different {} maps, past the limit of {}; the rest are not shown", sources.size(), array.IsColor ? "albedo and emissive" : "normal and metallic-roughness", MaxLayers);
			sources.resize(MaxLayers);
		}
		array.ReportedTooMany = overflows;

		// Layers that nothing uses any more are free, and stop holding their asset.
		bool changed = false;
		for (Ref<TextureSource>& layer : array.Layers)
			if (layer && std::ranges::find(sources, layer) == sources.end())
			{
				layer = nullptr;
				changed = true;
			}
		std::vector<Ref<TextureSource>> added;
		std::ranges::copy_if(sources, std::back_inserter(added), [&](const Ref<TextureSource>& source) { return std::ranges::find(array.Layers, source) == array.Layers.end(); });
		if (!changed && added.empty())
			return !array.Failed;
		array.Failed = false;
		std::erase_if(array.Rejected, [&](const Ref<TextureSource>& source) { return std::ranges::find(sources, source) == sources.end(); });
		if (sources.empty())
		{
			array.Texture = nullptr;
			array.Layers.clear();
			array.Memory.Resize(0);
			return true;
		}

		uint32_t largest = 0;
		for (const Ref<TextureSource>& source : sources)
			largest = std::max({ largest, source->Width, source->Height });
		const auto count = static_cast<uint32_t>(sources.size());
		const uint32_t size = GetLayerSize(count, largest);
		if (!array.Texture || array.Texture->getDesc().width != size || array.Layers.size() < count)
		{
			const uint32_t layers = GetLayerCount(count);
			array.Texture = CreateArray(size, static_cast<uint32_t>(std::bit_width(size)), layers, array, "");
			array.Memory.Resize(array.Texture ? static_cast<size_t>(GetArrayBytes(size, layers)) : 0);
			array.Layers.assign(layers, nullptr);
			array.Rejected.clear();
			added = std::move(sources);
		}

		std::vector<uint32_t> places;
		for (uint32_t layer = 0; layer < array.Layers.size() && places.size() < added.size(); layer++)
			if (!array.Layers[layer])
				places.push_back(layer);
		SV_CORE_ASSERT(places.size() == added.size(), "there is a layer for every picture");
		for (size_t i = 0; i < added.size(); i++)
			array.Layers[places[i]] = added[i];
		if (!array.Texture)
		{
			SV_CORE_ERROR("SceneRenderer: cannot create the texture of {} decal maps ({}x{})", count, size, size);
			array.Failed = true;
			return false;
		}

		std::vector<std::vector<std::vector<uint8_t>>> pictures(added.size());
		std::vector<std::string> errors(added.size());
		if (!JobSystem::Get().ParallelFor(static_cast<uint32_t>(added.size()), 1, [&](uint32_t begin, uint32_t end) {
				for (uint32_t i = begin; i < end; i++)
					pictures[i] = BuildMips(*added[i], array.IsColor, size, errors[i]);
			}))
		{
			SV_CORE_ERROR("SceneRenderer: a job that resizes decal maps failed");
			array.Failed = true;
			return false;
		}
		for (size_t i = 0; i < added.size(); i++)
		{
			if (pictures[i].empty())
			{
				SV_CORE_ERROR("SceneRenderer: '{}' cannot be a decal's map: {}", added[i]->Key, errors[i]);
				array.Rejected.push_back(added[i]);
				continue;
			}
			for (uint32_t mip = 0; mip < pictures[i].size(); mip++)
				commands->writeTexture(array.Texture, places[i], mip, pictures[i][mip].data(), size_t{ size >> mip } * 4);
		}
		return true;
	}

	GpuDecal DecalTextures::Describe(const PlacedDecal& decal, float fade) const
	{
		GpuDecal data = decal.Data;
		data.Color.w *= fade;
		data.Layers = glm::vec4(m_Colors.Find(decal.Albedo), m_Data.Find(decal.Normal), m_Data.Find(decal.MetallicRoughness), m_Colors.Find(decal.Emissive));
		// One whose picture did not fit or cannot be used shows nothing instead of a plain box, and does not glow all over.
		if (decal.Albedo && data.Layers.x < 0.0f)
			data.Color.w = 0.0f;
		if (decal.Emissive && data.Layers.w < 0.0f)
			data.Emissive = glm::vec4(0.0f, 0.0f, 0.0f, data.Emissive.w);
		return data;
	}

}
