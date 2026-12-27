#include "Suevite/Asset/SurfaceShader.h"

#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Renderer/ShaderSources.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <memory>
#include <set>

namespace Suevite {

	std::string_view ShaderSources::Find(std::string_view name)
	{
		for (const File& file : GetFiles())
			if (file.Name == name)
				return file.Text;
		return {};
	}

	const SurfaceShader::Parameter* SurfaceShader::FindParameter(std::string_view name) const
	{
		const auto it = std::ranges::find(Parameters, name, &Parameter::Name);
		return it != Parameters.end() ? &*it : nullptr;
	}

	const SurfaceShader::Texture* SurfaceShader::FindTexture(std::string_view name) const
	{
		const auto it = std::ranges::find(Textures, name, &Texture::Name);
		return it != Textures.end() ? &*it : nullptr;
	}

	namespace SurfaceShaderCompiler {

		namespace {

			struct TypeInfo
			{
				const char* Name;
				const char* Glsl;
				uint32_t Components;
				// Reads the value from its vec4.
				const char* Load;
			};
			// By ShaderParameterType.
			constexpr TypeInfo Types[] = {
				{ "float", "float", 1, "{}.x" },
				{ "vec2", "vec2", 2, "{}.xy" },
				{ "vec3", "vec3", 3, "{}.xyz" },
				{ "vec4", "vec4", 4, "{}" },
				{ "color", "vec4", 4, "{}" },
				{ "int", "int", 1, "int(round({}.x))" },
				{ "bool", "bool", 1, "{}.x != 0.0" },
			};
			static_assert(std::size(Types) == static_cast<size_t>(ShaderParameterType::Bool) + 1);
			// By ShaderTextureDefault.
			constexpr std::string_view TextureDefaults[] = { "white", "black", "gray", "normal" };
			static_assert(std::size(TextureDefaults) == static_cast<size_t>(ShaderTextureDefault::Normal) + 1);
			// By LightingModel.
			constexpr std::string_view LightingModels[] = { "lit", "unlit", "custom" };

			constexpr std::string_view SurfaceInclude = "<surface>";
			constexpr std::string_view ParametersInclude = "<parameters>";
			constexpr size_t MaxIncludeDepth = 16;
			// Textures follow the material's own bindings.
			constexpr size_t FirstTextureBinding = 10;

			// What surface code may not say, and why: every pass must agree on which pixels a mesh covers and where.
			struct Forbidden
			{
				std::string_view Word;
				std::string_view Reason;
			};
			constexpr Forbidden ForbiddenWords[] = {
				{ "discard", "set surface.Alpha and use a material with AlphaMode \"Mask\"" },
				{ "gl_FragDepth", "a surface shader cannot move the surface" },
				{ "layout", "bindings belong to the engine: declare inputs with #pragma param" },
				{ "uniform", "declare inputs with #pragma param" },
				{ "buffer", "declare inputs with #pragma param" },
				{ "main", "write void SurfaceMain(SurfaceInput fragment, inout Surface surface)" },
			};

			bool IsNameStart(char c)
			{
				return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
			}
			bool IsDigit(char c)
			{
				return c >= '0' && c <= '9';
			}

			// The text with comments blanked and backslash-continued lines left as they are, so lines keep their numbers.
			std::string BlankComments(std::string_view text)
			{
				std::string result(text);
				for (size_t i = 0; i + 1 < result.size(); i++)
				{
					if (result[i] != '/')
						continue;
					if (result[i + 1] == '/')
						while (i < result.size() && result[i] != '\n')
							result[i++] = ' ';
					else if (result[i + 1] == '*')
					{
						const size_t end = result.find("*/", i + 2);
						const size_t stop = end == std::string::npos ? result.size() : end + 2;
						for (; i < stop; i++)
							if (result[i] != '\n')
								result[i] = ' ';
						i--;
					}
				}
				return result;
			}

			// Calls visit(word) for every identifier or number until it returns false; whether it never did.
			template<typename Visit>
			bool ForEachWord(std::string_view text, Visit&& visit)
			{
				for (size_t i = 0; i < text.size();)
				{
					if (!IsNameStart(text[i]) && !IsDigit(text[i]))
					{
						i++;
						continue;
					}
					const size_t begin = i;
					while (i < text.size() && (IsNameStart(text[i]) || IsDigit(text[i])))
						i++;
					if (!visit(text.substr(begin, i - begin)))
						return false;
				}
				return true;
			}

			std::vector<std::string_view> SplitWords(std::string_view line)
			{
				std::vector<std::string_view> words;
				constexpr std::string_view Space = " \t\r\f\v";
				for (size_t begin = line.find_first_not_of(Space); begin != std::string_view::npos;)
				{
					const size_t end = std::min(line.find_first_of(Space, begin), line.size());
					words.push_back(line.substr(begin, end - begin));
					begin = line.find_first_not_of(Space, end);
				}
				return words;
			}

			// Every word of the engine's shader code, comments aside.
			const std::set<std::string, std::less<>>& GetEngineWords()
			{
				static const std::set<std::string, std::less<>> s_Words = [] {
					std::set<std::string, std::less<>> words;
					for (const ShaderSources::File& file : ShaderSources::GetFiles())
						ForEachWord(BlankComments(file.Text), [&](std::string_view word) {
							words.emplace(word);
							return true;
						});
					return words;
				}();
				return s_Words;
			}

			// Reads the declarations of one file and rejects what it may not contain. An included file declares nothing.
			class Scanner
			{
			public:
				Scanner(SurfaceShader* shader, std::string& error)
					: m_Shader(shader)
					, m_Error(error)
				{
				}

				bool Scan(std::string_view text)
				{
					if (text.find('\0') != std::string_view::npos)
						return Fail("the file holds a zero byte");
					const std::string blanked = BlankComments(text);
					for (size_t begin = 0; begin < blanked.size();)
					{
						const size_t end = std::min(blanked.find('\n', begin), blanked.size());
						m_Line++;
						if (!ScanLine(std::string_view(blanked).substr(begin, end - begin)))
							return false;
						begin = end + 1;
					}
					return true;
				}

			private:
				bool Fail(const std::string& problem)
				{
					m_Error = fmt::format("{}: {}", std::max(m_Line, 1), problem);
					return false;
				}

				bool ScanLine(std::string_view line)
				{
					const size_t first = line.find_first_not_of(" \t\r");
					if (first == std::string_view::npos)
						return true;
					if (line[first] == '#')
					{
						const std::string_view directive = line.substr(first + 1);
						const std::vector<std::string_view> words = SplitWords(directive);
						if (words.empty())
							return true;
						if (words[0] == "version" || words[0] == "extension" || words[0] == "line")
							return Fail(fmt::format("#{} is not allowed in a surface shader", words[0]));
						if (words[0].starts_with("if"))
							m_Conditions++;
						else if (words[0] == "endif" && m_Conditions > 0)
							m_Conditions--;
						else if (words[0] == "pragma" && words.size() > 1 && (words[1] == "param" || words[1] == "lighting"))
							return ScanDeclaration(words);
						if (words[0] == "include")
							return true;
					}
					return ScanWords(line);
				}

				bool ScanWords(std::string_view line)
				{
					return ForEachWord(line, [&](std::string_view word) {
						for (const Forbidden& forbidden : ForbiddenWords)
							if (word == forbidden.Word)
								return Fail(fmt::format("'{}' is not allowed in a surface shader: {}", word, forbidden.Reason));
						return true;
					});
				}

				bool ScanDeclaration(const std::vector<std::string_view>& words)
				{
					if (!m_Shader)
						return Fail(fmt::format("#pragma {} belongs in the .bshader file, not in a file it includes", words[1]));
					if (m_Conditions > 0)
						return Fail(fmt::format("#pragma {} cannot stand inside #if", words[1]));
					if (words[1] == "lighting")
					{
						const auto model = words.size() == 3 ? std::ranges::find(LightingModels, words[2]) : std::end(LightingModels);
						if (model == std::end(LightingModels))
							return Fail("expected #pragma lighting lit, unlit or custom");
						if (m_HasLighting)
							return Fail("#pragma lighting is given twice");
						m_HasLighting = true;
						m_Shader->Lighting = static_cast<SurfaceShader::LightingModel>(model - std::begin(LightingModels));
						return true;
					}
					if (words.size() < 4)
						return Fail("expected #pragma param <type> <Name> [default]");
					const std::string_view type = words[2];
					const std::string name(words[3]);
					if (!IsParameterName(name))
						return Fail(fmt::format("'{}' cannot name a parameter (a capital letter, then letters, digits and single '_', at most 64 characters)", name));
					if (m_Shader->FindParameter(name) || m_Shader->FindTexture(name))
						return Fail(fmt::format("parameter '{}' is declared twice", name));
					if (type == "texture" || type == "color_texture")
					{
						// Textures are macros, which would replace the engine's own names.
						if (GetEngineWords().contains(name))
							return Fail(fmt::format("'{}' cannot name a texture: the engine's shader code uses the name", name));
						SurfaceShader::Texture texture{ name, type == "color_texture" };
						if (words.size() > 4)
						{
							const auto value = std::ranges::find(TextureDefaults, words[4]);
							if (value == std::end(TextureDefaults) || words.size() > 5)
								return Fail(fmt::format("the default of texture '{}' must be white, black, gray or normal", name));
							texture.Default = static_cast<ShaderTextureDefault>(value - std::begin(TextureDefaults));
						}
						if (m_Shader->Textures.size() == SurfaceShader::MaxTextures)
							return Fail(fmt::format("a surface shader has at most {} textures", SurfaceShader::MaxTextures));
						m_Shader->Textures.push_back(std::move(texture));
						return true;
					}
					const auto info = std::ranges::find_if(Types, [&](const TypeInfo& candidate) { return type == candidate.Name; });
					if (info == std::end(Types))
						return Fail(fmt::format("unknown parameter type '{}' (expected float, vec2, vec3, vec4, color, int, bool, texture or color_texture)", type));
					SurfaceShader::Parameter parameter{ name, static_cast<ShaderParameterType>(info - std::begin(Types)) };
					if (words.size() > 4 && !ReadDefault(words, *info, parameter))
						return Fail(fmt::format("the default of {} '{}' must be {}", type, name, parameter.Type == ShaderParameterType::Bool ? "true or false" : fmt::format("{} finite {}", info->Components, parameter.Type == ShaderParameterType::Int ? "integer" : "number(s)")));
					if (m_Shader->Parameters.size() == SurfaceShader::MaxParameters)
						return Fail(fmt::format("a surface shader has at most {} parameters besides textures", SurfaceShader::MaxParameters));
					m_Shader->Parameters.push_back(std::move(parameter));
					return true;
				}

				static bool ReadDefault(const std::vector<std::string_view>& words, const TypeInfo& info, SurfaceShader::Parameter& parameter)
				{
					if (words.size() != 4 + static_cast<size_t>(info.Components))
						return false;
					if (parameter.Type == ShaderParameterType::Bool)
					{
						parameter.Default.x = words[4] == "true" ? 1.0f : 0.0f;
						return words[4] == "true" || words[4] == "false";
					}
					for (uint32_t i = 0; i < info.Components; i++)
					{
						const auto value = ParseNumber(words[4 + i]);
						if (!value || (parameter.Type == ShaderParameterType::Int && *value != std::round(*value)))
							return false;
						parameter.Default[static_cast<glm::length_t>(i)] = *value;
					}
					return true;
				}

				// GLSL's spellings (.5, 2.) as well as JSON's.
				static std::optional<float> ParseNumber(std::string_view text)
				{
					std::string number(text);
					if (const size_t point = number.find('.'); point != std::string::npos)
					{
						if (point + 1 == number.size() || !IsDigit(number[point + 1]))
							number.insert(point + 1, "0");
						if (point == 0 || !IsDigit(number[point - 1]))
							number.insert(point, "0");
					}
					float value = 0;
					const nlohmann::json parsed = ParseJson(number);
					return parsed.is_number() && JsonToFloat(parsed, value) ? std::optional(value) : std::nullopt;
				}

				SurfaceShader* m_Shader = nullptr;
				std::string& m_Error;
				int m_Line = 0;
				int m_Conditions = 0;
				bool m_HasLighting = false;
			};

			// The GLSL that <parameters> stands for.
			std::string MakeParameterCode(const SurfaceShader& shader)
			{
				std::string fields, loads, textures;
				for (size_t i = 0; i < shader.Parameters.size(); i++)
				{
					const SurfaceShader::Parameter& parameter = shader.Parameters[i];
					const TypeInfo& type = Types[static_cast<size_t>(parameter.Type)];
					fields += fmt::format("\t{} {};\n", type.Glsl, parameter.Name);
					loads += fmt::format("\tparams.{} = {};\n", parameter.Name, fmt::format(fmt::runtime(type.Load), fmt::format("record.UVRows[{}]", i)));
				}
				// GLSL has no empty structs.
				if (fields.empty())
					fields = "\tfloat Unused;\n";
				for (size_t i = 0; i < shader.Textures.size(); i++)
					textures += fmt::format("layout(set = 1, binding = {}) uniform texture2D u_SurfaceTexture{};\n#define {} sampler2D(u_SurfaceTexture{}, u_MaterialSampler)\n", FirstTextureBinding + i, i, shader.Textures[i].Name, i);
				return fmt::format("struct SurfaceParameters\n{{\n{}}};\nSurfaceParameters params;\nvoid LoadParameters(MaterialData record)\n{{\n{}}}\n{}", fields, loads, textures);
			}

			// Where a file's #include leads: relative to the file. Empty outside Assets/.
			std::string ResolveInclude(std::string_view from, std::string_view header)
			{
				std::string path = FileSystem::PathToGenericUtf8((FileSystem::PathFromUtf8(from).parent_path() / FileSystem::PathFromUtf8(header)).lexically_normal());
				return path.starts_with("Assets/") ? path : std::string();
			}

			// Resolves the engine's headers, the generated code and the project's .glsl files.
			class Includer final : public glslang::TShader::Includer
			{
			public:
				Includer(const std::string& path, std::string_view text, const std::string& parameters, const ReadFile& read)
					: m_Path(path)
					, m_Text(text)
					, m_Parameters(parameters)
					, m_Read(read)
				{
				}

				IncludeResult* includeSystem(const char* header, const char*, size_t) override
				{
					return Problem(fmt::format("cannot include <{}>: write the path in quotes", header));
				}

				IncludeResult* includeLocal(const char* header, const char* includer, size_t depth) override
				{
					const std::string_view from(includer);
					if (!from.starts_with("Assets/"))
					{
						if (header == ParametersInclude)
							return Add(header, m_Parameters);
						if (header == SurfaceInclude)
							return Add(m_Path, m_Text);
						const std::string_view text = ShaderSources::Find(header);
						return text.empty() ? Problem(fmt::format("the engine has no shader header '{}'", header)) : Add(header, text);
					}
					if (depth > MaxIncludeDepth)
						return Problem(fmt::format("files include each other more than {} deep", MaxIncludeDepth));
					const std::string path = ResolveInclude(from, header);
					if (path.empty())
						return Problem(fmt::format("'{}' is outside the project's Assets folder", header));
					if (FileSystem::GetLowercaseExtension(FileSystem::PathFromUtf8(path)) != IncludeExtension)
						return Problem(fmt::format("'{}' is not a {} file", path, IncludeExtension));
					m_Includes.insert(path);
					const std::optional<std::string> text = m_Read(path);
					if (!text)
						return Problem(fmt::format("cannot read '{}'", path));
					m_Bytes += text->size();
					if (m_Bytes > MaxSourceBytes)
						return Problem(fmt::format("the shader and what it includes exceed {} bytes", MaxSourceBytes));
					std::string error;
					if (!Scanner(nullptr, error).Scan(*text))
						return Problem(fmt::format("{}:{}", path, error), true);
					return Add(path, *text);
				}

				void releaseInclude(IncludeResult*) override {}

				const std::set<std::string>& GetIncludes() const { return m_Includes; }
				// The first problem, which glslang's own message only wraps; empty without one.
				const std::string& GetProblem() const { return m_Problem; }
				bool ProblemNamesItsLine() const { return m_ProblemNamesItsLine; }

			private:
				struct Content
				{
					std::string Text;
					std::unique_ptr<IncludeResult> Result;
				};

				IncludeResult* Add(const std::string& name, std::string_view text)
				{
					// Kept until the end: glslang's messages point into the names.
					auto content = std::make_unique<Content>();
					content->Text = text;
					content->Result = std::make_unique<IncludeResult>(name, content->Text.data(), content->Text.size(), nullptr);
					m_Contents.push_back(std::move(content));
					return m_Contents.back()->Result.get();
				}

				IncludeResult* Problem(std::string problem, bool namesItsLine = false)
				{
					if (m_Problem.empty())
					{
						m_Problem = std::move(problem);
						m_ProblemNamesItsLine = namesItsLine;
					}
					return nullptr;
				}

				const std::string& m_Path;
				std::string_view m_Text;
				const std::string& m_Parameters;
				const ReadFile& m_Read;
				std::vector<std::unique_ptr<Content>> m_Contents;
				std::set<std::string> m_Includes;
				std::string m_Problem;
				bool m_ProblemNamesItsLine = false;
				size_t m_Bytes = 0;
			};

			// The engine shader a pass is compiled from, and what it defines.
			struct PassInfo
			{
				const char* File;
				const char* Defines;
			};
			// By SurfaceShader::Pass.
			constexpr PassInfo Passes[] = {
				{ "PBRPass.glsl", "" },
				{ "PBRPass.glsl", "#define SUEVITE_REFLECTIONS\n" },
				{ "DepthNormalPass.glsl", "" },
				{ "DepthNormalPass.glsl", "#define SUEVITE_MOTION\n" },
				{ "DepthNormalPass.glsl", "#define SUEVITE_PICKING\n" },
				{ "DepthNormalPass.glsl", "#define SUEVITE_PICKING\n#define SUEVITE_MOTION\n" },
				{ "Pick.frag", "" },
				{ "ShadowSurfacePass.glsl", "" },
			};
			static_assert(std::size(Passes) == SurfaceShader::PassCount);

			// glslang's log as "<file>:<line>: <problem>" lines. A mistake in the project's code makes the engine's code around it
			// fail too, which says nothing more, so that is told only when it is all there is.
			std::string DescribeLog(std::string_view log, const std::string& path)
			{
				constexpr std::string_view Prefix = "ERROR: ";
				std::string result, engine;
				for (size_t begin = 0; begin < log.size();)
				{
					const size_t end = std::min(log.find('\n', begin), log.size());
					std::string_view line = log.substr(begin, end - begin);
					begin = end + 1;
					line = line.substr(0, line.find_last_not_of(" \r") + 1);
					// The last line only counts them.
					if (!line.starts_with(Prefix) || line.find("compilation errors") != std::string_view::npos)
						continue;
					line.remove_prefix(Prefix.size());
					if (line.starts_with("Assets/"))
						result += (result.empty() ? "" : "\n") + std::string(line);
					else if (engine.empty())
						engine = fmt::format("{}: {} (in the engine's code around it: check SurfaceMain's signature and that every brace is closed)", path, line);
				}
				if (!result.empty())
					return result;
				return engine.empty() ? path + ": " + std::string(log) : engine;
			}

			std::optional<std::vector<uint32_t>> CompilePass(const SurfaceShader& shader, const PassInfo& pass, const std::string& path, Includer& includer, std::string& outError)
			{
				// glslang counts its users; the engine is one until the process ends.
				static const bool s_Initialized = glslang::InitializeProcess();
				if (!s_Initialized)
				{
					outError = path + ": the shader compiler did not start";
					return std::nullopt;
				}
				const std::string preamble = fmt::format("#extension GL_GOOGLE_include_directive : require\n#define SUEVITE_SURFACE_SHADER\n#define MAX_CASCADES {}\n#define MAX_LIGHTS {}\n{}{}", SV_SHADOW_CASCADE_COUNT, SV_MAX_LIGHTS, pass.Defines,
														 shader.Lighting == SurfaceShader::LightingModel::Unlit ? "#define SUEVITE_LIGHTING_UNLIT\n" : (shader.Lighting == SurfaceShader::LightingModel::Custom ? "#define SUEVITE_LIGHTING_CUSTOM\n" : ""));
				const std::string_view source = ShaderSources::Find(pass.File);
				const char* text = source.data();
				const int length = static_cast<int>(source.size());
				const char* name = pass.File;

				constexpr int GlslVersion = 450;
				constexpr auto Messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
				glslang::TShader stage(EShLangFragment);
				stage.setStringsWithLengthsAndNames(&text, &length, &name, 1);
				stage.setPreamble(preamble.c_str());
				stage.setEnvInput(glslang::EShSourceGlsl, EShLangFragment, glslang::EShClientVulkan, 100);
				stage.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_2);
				stage.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
				if (!stage.parse(GetDefaultResources(), GlslVersion, false, Messages, includer))
				{
					if (includer.GetProblem().empty())
						outError = DescribeLog(stage.getInfoLog(), path);
					else
						outError = includer.ProblemNamesItsLine() ? includer.GetProblem() : path + ": " + includer.GetProblem();
					return std::nullopt;
				}
				glslang::TProgram program;
				program.addShader(&stage);
				if (!program.link(Messages))
				{
					outError = DescribeLog(program.getInfoLog(), path);
					return std::nullopt;
				}
				std::vector<uint32_t> code;
				glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), code);
				if (code.empty())
				{
					outError = path + ": the shader compiler wrote no code";
					return std::nullopt;
				}
				return code;
			}

		}

		uint32_t GetComponentCount(ShaderParameterType type)
		{
			return Types[static_cast<size_t>(type)].Components;
		}

		const char* GetTypeName(ShaderParameterType type)
		{
			return Types[static_cast<size_t>(type)].Name;
		}

		std::string_view GetTextureDefaultName(ShaderTextureDefault value)
		{
			return TextureDefaults[static_cast<size_t>(value)];
		}

		std::string_view GetLightingName(SurfaceShader::LightingModel model)
		{
			return LightingModels[static_cast<size_t>(model)];
		}

		bool IsParameterName(std::string_view name)
		{
			constexpr size_t MaxLength = 64;
			// GLSL's own words start with a small letter, and it reserves "__".
			return !name.empty() && name.size() <= MaxLength && name[0] >= 'A' && name[0] <= 'Z' && name.find("__") == std::string_view::npos && std::ranges::all_of(name, [](char c) { return IsNameStart(c) || IsDigit(c); });
		}

		bool IsShaderFile(std::string_view path)
		{
			return FileSystem::GetLowercaseExtension(FileSystem::PathFromUtf8(path)) == Extension;
		}

		std::vector<std::string> FindIncludes(const std::string& path, std::string_view text)
		{
			std::vector<std::string> includes;
			const std::string blanked = BlankComments(text);
			for (size_t begin = 0; begin < blanked.size();)
			{
				const size_t end = std::min(blanked.find('\n', begin), blanked.size());
				const std::string_view line = std::string_view(blanked).substr(begin, end - begin);
				begin = end + 1;
				const size_t open = line.find('"');
				const size_t close = open != std::string_view::npos ? line.find('"', open + 1) : open;
				const size_t hash = line.find_first_not_of(" \t");
				if (close == std::string_view::npos || line[hash] != '#' || SplitWords(line.substr(hash + 1, open - hash - 1)) != std::vector<std::string_view>{ "include" })
					continue;
				if (std::string include = ResolveInclude(path, line.substr(open + 1, close - open - 1)); !include.empty())
					includes.push_back(std::move(include));
			}
			return includes;
		}

		std::optional<SurfaceShader> ParseDeclarations(std::string_view text, std::string& outError)
		{
			SurfaceShader shader;
			if (text.size() > MaxSourceBytes)
			{
				outError = fmt::format("1: the file exceeds {} bytes", MaxSourceBytes);
				return std::nullopt;
			}
			if (!Scanner(&shader, outError).Scan(text))
				return std::nullopt;
			return shader;
		}

		Ref<const SurfaceShader> Compile(const std::string& path, std::string_view text, const ReadFile& read, std::string& outError, std::vector<std::string>* outIncludes)
		{
			// What tells the project's files from the engine's in messages and includes.
			if (!path.starts_with("Assets/"))
			{
				outError = "'" + path + "' is outside Assets/";
				return nullptr;
			}
			std::string problem;
			auto declared = ParseDeclarations(text, problem);
			if (!declared)
			{
				outError = path + ":" + problem;
				return nullptr;
			}
			const Ref<SurfaceShader> shader = CreateRef<SurfaceShader>(std::move(*declared));
			const std::string parameters = MakeParameterCode(*shader);
			std::set<std::string> includes;
			bool compiled = true;
			for (size_t pass = 0; pass < SurfaceShader::PassCount && compiled; pass++)
			{
				Includer includer(path, text, parameters, read);
				auto code = CompilePass(*shader, Passes[pass], path, includer, outError);
				includes.insert(includer.GetIncludes().begin(), includer.GetIncludes().end());
				compiled = code.has_value();
				if (code)
					shader->Code[pass] = std::move(*code);
			}
			shader->Includes.assign(includes.begin(), includes.end());
			if (outIncludes)
				*outIncludes = shader->Includes;
			return compiled ? shader : nullptr;
		}

	}

}
