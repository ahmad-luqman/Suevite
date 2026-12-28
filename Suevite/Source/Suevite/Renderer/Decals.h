#pragma once

#include "Suevite/Asset/TextureSource.h"
#include "Suevite/Core/Base.h"
#include "Suevite/Core/MemoryTracker.h"
#include "Suevite/Core/UUID.h"
#include "Suevite/Math/AABB.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace Suevite {

	struct Frustum;
	class Scene;
	struct DecalComponent;

	// Decals in view that one picture draws; past them, the ones that count least are left out.
	inline constexpr uint32_t MaxSceneDecals = 256;
	// Each cluster has one bit per decal.
	inline constexpr uint32_t DecalMaskWords = MaxSceneDecals / 32;

	// DecalData in Include/LightData.glsl.
	struct GpuDecal
	{
		glm::vec4 Center;              // w: unused
		std::array<glm::vec4, 3> Axes; // From the middle of the box to its sides, w: 1 / length squared.
		glm::vec4 Color;               // w: opacity
		glm::vec4 Emissive;            // w: strength of the albedo
		glm::vec4 Surface;             // metallic, roughness, strength of both, strength of the normal map
		glm::vec4 Angle;               // x: cosine where it is gone, y: 1 / how much more until it is whole
		glm::vec4 Layers;              // Of the albedo, normal, metallic-roughness and emissive maps; -1 for none.
	};
	static_assert(sizeof(GpuDecal) == 144);

	// Shared validation for authored components: the problem, or empty.
	std::string ValidateDecal(const DecalComponent& decal);

	// A decal placed in the world.
	struct PlacedDecal
	{
		UUID Entity = 0;
		uint32_t Priority = 0;
		float DrawDistance = 0.0f;
		// All but the layers.
		GpuDecal Data{};
		// Null for none.
		Ref<TextureSource> Albedo, Normal, MetallicRoughness, Emissive;

		AABB GetBounds() const;
	};
	using DecalTextureResolver = std::function<Ref<TextureSource>(const std::string& key)>;
	// The enabled decals that show something, in the order they are drawn: a later one covers the earlier ones. One whose albedo
	// map is not there (yet) is left out, as it would be a plain box.
	std::vector<PlacedDecal> CollectDecals(Scene& scene, const DecalTextureResolver& resolve);

	struct DecalSelection
	{
		// Indices of the decals to draw, in the same order, and what is left of each one's opacity at its distance.
		std::vector<uint32_t> Selected;
		std::vector<float> Fades;
		uint32_t Skipped = 0;
	};
	// Those in view. Past `limit`, a lower Priority goes first, and among equals the one that looks smallest.
	DecalSelection SelectDecals(std::span<const PlacedDecal> decals, const Frustum& frustum, const glm::vec3& camera, uint32_t limit = MaxSceneDecals);

	// Where a surface is in a decal's picture. The CPU's version of Include/Decals.glsl, the tests' oracle, up to the textures.
	struct DecalLookup
	{
		glm::vec2 UV = glm::vec2(0.0f);
		float Share = 0.0f; // Opacity times the fade by angle; 0 outside the box.
	};
	DecalLookup LookUpDecal(const GpuDecal& decal, const glm::vec3& position, const glm::vec3& surfaceNormal);

	// True when some of the decal's box may be on the inner side of all planes (LightClusterPlanes).
	bool DecalIntersects(const std::array<glm::vec4, 6>& planes, const GpuDecal& decal, float relativeTolerance = 1e-4f);

	// The pictures of the scene's decals on the GPU: an array for colors and one for normals, roughness and metallic. Every
	// picture is resized to one layer, so none can show at another's edges. The size depends only on what the scene uses.
	class DecalTextures
	{
	public:
		static constexpr uint32_t MaxSize = 1024;
		static constexpr uint32_t MaxLayers = 256;
		static constexpr uint64_t MaxBytes = 96ull * 1024 * 1024; // Of each array.

		// The side of every layer for `count` pictures whose longest side is `largest`.
		static uint32_t GetLayerSize(uint32_t count, uint32_t largest);
		static uint32_t GetLayerCount(uint32_t count);
		// A picture resized to `size` squared with all its mips, RGBA8. Colors are filtered in linear space and multiplied by
		// their alpha, so that what is behind a cutout does not bleed into it. Empty with outError for one that cannot be read.
		static std::vector<std::vector<uint8_t>> BuildMips(const TextureSource& source, bool color, uint32_t size, std::string& outError);

		bool Initialize(nvrhi::IDevice* device);
		// Uploads what `decals` use and is not there yet. False when a texture cannot be created, logged once until the set changes.
		bool Prepare(nvrhi::ICommandList* commands, std::span<const PlacedDecal> decals);
		// `decal` must be one Prepare was given.
		GpuDecal Describe(const PlacedDecal& decal, float fade) const;
		// Single unwritten texels while there is nothing to show, so that descriptors are valid.
		nvrhi::ITexture* GetColors() const { return m_Colors.Get(); }
		nvrhi::ITexture* GetData() const { return m_Data.Get(); }

	private:
		struct LayerArray
		{
			bool IsColor = false;
			const char* Name = "";
			nvrhi::TextureHandle Fallback, Texture;
			// By layer; null for a free one.
			std::vector<Ref<TextureSource>> Layers;
			// Those among them that cannot be shown. They keep their layer, so that each is reported once.
			std::vector<Ref<TextureSource>> Rejected;
			bool Failed = false;
			bool ReportedTooMany = false;
			MemoryAllocation Memory{ MemoryCategory::GpuTextures };

			nvrhi::ITexture* Get() const { return Texture ? Texture : Fallback; }
			// -1 for one that has no layer or cannot be shown.
			float Find(const Ref<TextureSource>& source) const;
		};

		nvrhi::TextureHandle CreateArray(uint32_t size, uint32_t mips, uint32_t layers, const LayerArray& array, const char* suffix) const;
		bool Prepare(nvrhi::ICommandList* commands, LayerArray& array, std::vector<Ref<TextureSource>> sources);

		nvrhi::IDevice* m_Device = nullptr;
		LayerArray m_Colors, m_Data;
	};

}
