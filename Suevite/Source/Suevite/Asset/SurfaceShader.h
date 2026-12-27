#pragma once

#include "Suevite/Core/Base.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Suevite {

	// What a surface shader's numeric parameter is in GLSL. Each occupies one vec4 of the parameter record.
	enum class ShaderParameterType : uint8_t
	{
		Float,
		Vec2,
		Vec3,
		Vec4,
		// A vec4 that editors show as a color.
		Color,
		Int,
		Bool,
	};

	// What a surface shader's texture reads while a material gives it none (or while it loads).
	enum class ShaderTextureDefault : uint8_t
	{
		White,
		Black,
		Gray,
		// A flat tangent-space normal.
		Normal,
	};

	// A project's own surface code (.bshader), compiled for every mesh pass. Immutable once published; AssetManager loads and
	// caches it, the renderer makes pipelines from it.
	struct SurfaceShader
	{
		// The mesh passes a surface shader is compiled into.
		enum class Pass : uint8_t
		{
			Lighting,
			// The same with what screen-space reflections replace.
			LightingReflections,
			Prepass,
			PrepassMotion,
			PrepassPick,
			PrepassPickMotion,
			// Editor clicks on blended meshes.
			Pick,
			// Shadows of alpha-tested materials.
			Shadow,
		};
		static constexpr size_t PassCount = static_cast<size_t>(Pass::Shadow) + 1;

		enum class LightingModel : uint8_t
		{
			// The engine's lighting.
			Lit,
			// Albedo + Emissive as they are.
			Unlit,
			// The shader's LightMain for every light, with the engine's ambient light.
			Custom,
		};

		struct Parameter
		{
			std::string Name;
			ShaderParameterType Type = ShaderParameterType::Float;
			glm::vec4 Default = glm::vec4(0.0f);
			bool operator==(const Parameter&) const = default;
		};
		struct Texture
		{
			std::string Name;
			// Holds sRGB color (color_texture) rather than data.
			bool Color = false;
			ShaderTextureDefault Default = ShaderTextureDefault::White;
			bool operator==(const Texture&) const = default;
		};

		// One record of the material buffer holds the values, and set 1 has these many slots after the material's own.
		static constexpr size_t MaxParameters = 16;
		static constexpr size_t MaxTextures = 8;

		std::vector<Parameter> Parameters;
		std::vector<Texture> Textures;
		LightingModel Lighting = LightingModel::Lit;
		// Project-relative paths of the .glsl files the code includes, sorted.
		std::vector<std::string> Includes;
		// SPIR-V, by Pass.
		std::array<std::vector<uint32_t>, PassCount> Code;

		const Parameter* FindParameter(std::string_view name) const;
		const Texture* FindTexture(std::string_view name) const;
	};

	// Reads and compiles surface shader files. Safe on any thread.
	namespace SurfaceShaderCompiler {

		inline constexpr std::string_view Extension = ".bshader";
		inline constexpr std::string_view IncludeExtension = ".glsl";
		// Of one shader with everything it includes, counted once per inclusion.
		inline constexpr size_t MaxSourceBytes = 1u << 20;

		// What a new shader starts from.
		inline constexpr std::string_view Template = R"(// A surface shader: see Docs/CustomShaders.md. A material uses it through its Shader field.
#pragma param color Tint 1 1 1 1
#pragma param float PulseSpeed 0

void SurfaceMain(SurfaceInput fragment, inout Surface surface)
{
	// surface holds what the material's own values and maps say.
	surface.Albedo *= params.Tint.rgb;
	surface.Emissive += surface.Albedo * (0.5 - 0.5 * cos(fragment.Time * params.PulseSpeed));
}
)";

		// Component count of a parameter's value ("Float" 1, "Color" 4).
		uint32_t GetComponentCount(ShaderParameterType type);
		// The type as a #pragma names it ("float", "color").
		const char* GetTypeName(ShaderParameterType type);
		// "white", "black", "gray" or "normal".
		std::string_view GetTextureDefaultName(ShaderTextureDefault value);
		// "lit", "unlit" or "custom".
		std::string_view GetLightingName(SurfaceShader::LightingModel model);
		// A capital letter, then letters, digits and single '_', at most 64 characters.
		bool IsParameterName(std::string_view name);

		bool IsShaderFile(std::string_view path);

		// The declarations of a shader's text (its #pragma lines), without compiling: Parameters, Textures and Lighting are
		// filled. Fails with "<line>: <problem>". Also rejects what surface code may not contain.
		std::optional<SurfaceShader> ParseDeclarations(std::string_view text, std::string& outError);

		// The project-relative paths of the .glsl files that a file at `path` names in #include lines, whatever conditions they
		// stand in; those outside Assets/ are left out.
		std::vector<std::string> FindIncludes(const std::string& path, std::string_view text);

		// Text of a project-relative file, or nullopt when it cannot be read.
		using ReadFile = std::function<std::optional<std::string>(const std::string& path)>;
		// Compiles the shader at `path` for every pass. A failure names the file and line ("Assets/Shaders/Water.bshader:12:
		// ..."). outIncludes gets what was included also when compilation fails, so that a fixed include is noticed.
		Ref<const SurfaceShader> Compile(const std::string& path, std::string_view text, const ReadFile& read, std::string& outError, std::vector<std::string>* outIncludes = nullptr);

	}

}
