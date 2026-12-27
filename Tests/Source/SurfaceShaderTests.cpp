#include <doctest/doctest.h>

#include <Suevite/Asset/AssetManager.h>
#include <Suevite/Asset/MaterialAsset.h>
#include <Suevite/Asset/SurfaceShader.h>
#include <Suevite/Asset/Thumbnails.h>
#include <Suevite/Automation/CommandRegistry.h>
#include <Suevite/Core/JsonUtils.h>
#include <Suevite/Project/ProjectValidator.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/SceneSerializer.h>

#include "AnimationTestUtils.h"
#include "AutomationTestUtils.h"
#include "MaterialAssetDraft.h"
#include "TestUtils.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace Suevite;
using json = nlohmann::json;
using AnimationTest::ClearAssetCache;
using SueviteTest::Run;
using SueviteTest::RunError;
using SueviteTest::TempProject;

namespace {

	using SueviteTest::Contains;

	const std::string s_Path = "Assets/Shaders/Test.bshader";

	// Compiles text with `files` as the project's other files.
	Ref<const SurfaceShader> Compile(const std::string& text, std::string& error, const std::map<std::string, std::string>& files = {})
	{
		return SurfaceShaderCompiler::Compile(s_Path, text, [&](const std::string& path) {
			const auto it = files.find(path);
			return it != files.end() ? std::optional(it->second) : std::nullopt; }, error);
	}

	bool Contains(const std::vector<std::string>& items, const std::string& item)
	{
		return std::ranges::find(items, item) != items.end();
	}

	std::string DeclarationError(const std::string& text)
	{
		std::string error;
		CHECK_FALSE(SurfaceShaderCompiler::ParseDeclarations(text, error));
		return error;
	}

	// The text as an editor on Windows saves it.
	std::string WithCrlf(std::string text)
	{
		for (size_t end = text.find('\n'); end != std::string::npos; end = text.find('\n', end + 2))
			text.insert(end, 1, '\r');
		return text;
	}

	constexpr const char* s_Minimal = "void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Albedo = vec3(1, 0, 0);\n}\n";

}

TEST_CASE("Surface shader declarations")
{
	std::string error;
	const auto shader = SurfaceShaderCompiler::ParseDeclarations(
		"// #pragma param float Commented\n/* #pragma param float Too */\n"
		"#pragma param float Speed 1.5\n  #  pragma param vec2 Scroll .5 -2.\n#pragma param color Tint 1 0.5 0 1\n#pragma param int Steps 4\n"
		"#pragma param bool Glow true\n#pragma param vec3 Unset\n#pragma param texture Noise gray\n#pragma param color_texture Detail\n#pragma lighting custom\r\n",
		error);
	REQUIRE_MESSAGE(shader, error);
	const std::vector<SurfaceShader::Parameter> expected = {
		{ "Speed", ShaderParameterType::Float, { 1.5f, 0, 0, 0 } },
		{ "Scroll", ShaderParameterType::Vec2, { 0.5f, -2.0f, 0, 0 } },
		{ "Tint", ShaderParameterType::Color, { 1.0f, 0.5f, 0, 1.0f } },
		{ "Steps", ShaderParameterType::Int, { 4.0f, 0, 0, 0 } },
		{ "Glow", ShaderParameterType::Bool, { 1.0f, 0, 0, 0 } },
		{ "Unset", ShaderParameterType::Vec3, glm::vec4(0) },
	};
	CHECK(shader->Parameters == expected);
	CHECK(shader->Textures == std::vector<SurfaceShader::Texture>{ { "Noise", false, ShaderTextureDefault::Gray }, { "Detail", true, ShaderTextureDefault::White } });
	CHECK(shader->Lighting == SurfaceShader::LightingModel::Custom);
	CHECK(shader->FindParameter("Tint") == &shader->Parameters[2]);
	CHECK(shader->FindParameter("Noise") == nullptr);
	CHECK(shader->FindTexture("Noise") == &shader->Textures[0]);
}

TEST_CASE("Surface shader declarations name the line of a mistake")
{
	const auto fails = [](const std::string& text, const std::string& expected) {
		const std::string error = DeclarationError(text);
		CHECK_MESSAGE(error.find(expected) == 0, text, " -> ", error);
	};
	fails("\n\n#pragma param float speed", "3: 'speed' cannot name a parameter");
	fails("#pragma param float", "1: expected #pragma param");
	fails("#pragma param double Speed", "1: unknown parameter type 'double'");
	fails("#pragma param float Speed fast", "1: the default of float 'Speed' must be 1 finite number");
	fails("#pragma param float Speed 1e60", "1: the default of float 'Speed'");
	fails("#pragma param vec2 Scroll 1", "1: the default of vec2 'Scroll' must be 2 finite");
	fails("#pragma param float Speed 1 2", "1: the default of float 'Speed'");
	fails("#pragma param int Steps 1.5", "1: the default of int 'Steps' must be 1 finite integer");
	fails("#pragma param bool Glow 1", "1: the default of bool 'Glow' must be true or false");
	fails("#pragma param texture Noise red", "1: the default of texture 'Noise'");
	fails("#pragma param float A\n#pragma param texture A", "2: parameter 'A' is declared twice");
	fails("#pragma param float A__B", "1: 'A__B' cannot name");
	// A macro of this name would rewrite the engine's own code.
	fails("#pragma param texture Albedo", "1: 'Albedo' cannot name a texture");
	fails("#pragma lighting toon", "1: expected #pragma lighting");
	fails("#pragma lighting lit\n#pragma lighting unlit", "2: #pragma lighting is given twice");
	fails("#if 1\n#pragma param float A\n#endif", "2: #pragma param cannot stand inside #if");
	fails("#version 450", "1: #version is not allowed");
	fails("#extension GL_EXT_debug_printf : enable", "1: #extension is not allowed");
	fails("/*\n*/ void F() { discard; }", "2: 'discard' is not allowed");
	fails("#define KILL discard", "1: 'discard' is not allowed");
	fails("layout(location = 0) in vec3 X;", "1: 'layout' is not allowed");
	fails("void main() {}", "1: 'main' is not allowed");
	fails(std::string("a\0b", 3), "1: the file holds a zero byte");

	std::string many;
	for (size_t i = 0; i <= SurfaceShader::MaxParameters; i++)
		many += "#pragma param float P" + std::to_string(i) + "\n";
	fails(many, "17: a surface shader has at most 16 parameters");
	many.clear();
	for (size_t i = 0; i <= SurfaceShader::MaxTextures; i++)
		many += "#pragma param texture T" + std::to_string(i) + "\n";
	fails(many, "9: a surface shader has at most 8 textures");
	// Only whole words count, and comments do not.
	std::string error;
	CHECK(SurfaceShaderCompiler::ParseDeclarations("int discarded; // discard\nfloat domain;", error));
}

TEST_CASE("Surface shader compiles for every pass")
{
	std::string error;
	const auto minimal = Compile(s_Minimal, error);
	REQUIRE_MESSAGE(minimal, error);
	for (const auto& code : minimal->Code)
	{
		REQUIRE(code.size() > 5);
		CHECK(code[0] == 0x07230203u);
	}

	// Everything the interface offers, in one shader.
	const std::string everything = R"(#pragma param float Speed 1.0
#pragma param vec2 Scroll 0.1 0
#pragma param vec3 Offset
#pragma param vec4 Mask 1 1 1 1
#pragma param color Tint 1 1 1 1
#pragma param int Steps 3
#pragma param bool Glow true
#pragma param texture Noise black
#pragma param texture Bumps normal
#pragma param color_texture Detail
#pragma lighting custom

void SurfaceMain(SurfaceInput fragment, inout Surface surface)
{
	vec2 uv = fragment.UV + params.Scroll * fragment.Time * params.Speed + fragment.UV1 + fragment.ScreenUV;
	surface.Albedo *= texture(Detail, uv).rgb * params.Tint.rgb * params.Mask.x;
	surface.Alpha = texture(Noise, uv).r;
	surface.Normal = MapNormal(fragment.WorldNormal, fragment.WorldTangent, texture(Bumps, uv).xyz, uv, fragment.WorldPosition, 1.0, true);
	if (params.Glow && fragment.FrontFacing)
		surface.Emissive += FresnelSchlick(dot(surface.Normal, fragment.ViewDirection), vec3(0.04)) + params.Offset;
	surface.Metallic = float(params.Steps);
	surface.Roughness = 0.2;
	surface.Occlusion = 0.5;
	surface.Clearcoat = 1.0;
	surface.ClearcoatRoughness = 0.0;
	surface.ClearcoatNormal = fragment.WorldNormal;
	surface.Transmission = 0.5;
}

vec3 LightMain(SurfaceInput fragment, Surface surface, LightInput light)
{
	float steps = float(params.Steps);
	return surface.Albedo * light.Radiance * floor(max(dot(surface.Normal, light.Direction), 0.0) * steps) / steps + fragment.Time;
}
)";
	const auto full = Compile(everything, error);
	REQUIRE_MESSAGE(full, error);
	CHECK(full->Parameters.size() == 7);
	CHECK(full->Textures.size() == 3);
	CHECK(Compile(std::string("#pragma lighting unlit\n") + s_Minimal, error));
}

TEST_CASE("Surface shader compile errors name the file and line")
{
	const auto fails = [](const std::string& text, const std::string& expected, const std::map<std::string, std::string>& files = {}) {
		std::string error;
		CHECK_FALSE(Compile(text, error, files));
		CHECK_MESSAGE(error.find(expected) == 0, error);
	};
	fails("void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Albedo = missing;\n}\n", s_Path + ":3: 'missing' : undeclared identifier");
	fails("#pragma param float speed\n", s_Path + ":1: 'speed' cannot name");
	fails("float F() { return 1.0; }\n", s_Path + ": ");
	fails("void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n", s_Path + ": ");
	fails(std::string("#pragma lighting custom\n") + s_Minimal, s_Path + ": ");
	// Relative to the including file, within Assets, .glsl only.
	fails(std::string("#include \"Missing.glsl\"\n") + s_Minimal, s_Path + ": cannot read 'Assets/Shaders/Missing.glsl'");
	fails(std::string("#include \"../../Secret.glsl\"\n") + s_Minimal, s_Path + ": '../../Secret.glsl' is outside");
	fails(std::string("#include \"A.lua\"\n") + s_Minimal, s_Path + ": 'Assets/Shaders/A.lua' is not a .glsl file", { { "Assets/Shaders/A.lua", "" } });
	fails(std::string("#include \"A.glsl\"\n") + s_Minimal, s_Path + ": files include each other", { { "Assets/Shaders/A.glsl", "#include \"A.glsl\"\n" } });
	fails(std::string("#include \"A.glsl\"\n") + s_Minimal, "Assets/Shaders/A.glsl:2: 'discard' is not allowed", { { "Assets/Shaders/A.glsl", "\nvoid F() { discard; }\n" } });
	fails(std::string("#include \"A.glsl\"\n") + s_Minimal, "Assets/Shaders/A.glsl:1: #pragma param belongs in", { { "Assets/Shaders/A.glsl", "#pragma param float A\n" } });
	fails(std::string("#include \"A.glsl\"\n") + s_Minimal, "Assets/Shaders/A.glsl:2: 'nope' : undeclared", { { "Assets/Shaders/A.glsl", "\nfloat F() { return nope; }\n" } });
}

TEST_CASE("Surface shader includes are its dependencies")
{
	std::string error;
	std::vector<std::string> includes;
	const std::map<std::string, std::string> files = { { "Assets/Lib/Noise.glsl", "#include \"Hash.glsl\"\nfloat Noise1(vec2 p) { return Hash(p); }\n" }, { "Assets/Lib/Hash.glsl", "float Hash(vec2 p) { return fract(sin(dot(p, vec2(12.9, 78.2))) * 43758.5); }\n" } };
	const auto read = [&](const std::string& path) {
		const auto it = files.find(path);
		return it != files.end() ? std::optional(it->second) : std::nullopt;
	};
	const std::string text = "#include \"../Lib/Noise.glsl\"\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Roughness = Noise1(fragment.UV);\n}\n";
	const auto shader = SurfaceShaderCompiler::Compile(s_Path, text, read, error, &includes);
	REQUIRE_MESSAGE(shader, error);
	CHECK(shader->Includes == std::vector<std::string>{ "Assets/Lib/Hash.glsl", "Assets/Lib/Noise.glsl" });
	CHECK(includes == shader->Includes);
	// Also after a failure, so that a file that appears is noticed.
	CHECK_FALSE(SurfaceShaderCompiler::Compile(s_Path, "#include \"Later.glsl\"\n", read, error, &includes));
	CHECK(includes == std::vector<std::string>{ "Assets/Shaders/Later.glsl" });
}

TEST_CASE("Surface shaders with CRLF line ends compile, include and keep their line numbers")
{
	const std::string text = WithCrlf("#pragma param float Speed 2\n// A comment\n#include \"Red.glsl\"\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Albedo = Red() * params.Speed;\n}\n");
	const std::map<std::string, std::string> files = { { "Assets/Shaders/Red.glsl", WithCrlf("// Red\nvec3 Red()\n{\n\treturn vec3(1, 0, 0);\n}\n") } };
	std::string error;
	const auto shader = Compile(text, error, files);
	REQUIRE_MESSAGE(shader, error);
	CHECK(shader->Parameters.size() == 1);
	CHECK(shader->Includes == std::vector<std::string>{ "Assets/Shaders/Red.glsl" });
	CHECK(SurfaceShaderCompiler::FindIncludes(s_Path, text) == shader->Includes);

	CHECK_FALSE(Compile(WithCrlf("// One\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Albedo = Missing;\n}\n"), error));
	CHECK_MESSAGE(Contains(error, "Assets/Shaders/Test.bshader:4:"), error);
	CHECK_FALSE(Compile(WithCrlf("// One\n#pragma param float speed\n"), error));
	CHECK_MESSAGE(Contains(error, "Assets/Shaders/Test.bshader:2:"), error);
}

TEST_CASE("The new shader template compiles, and includes are found without compiling")
{
	std::string error;
	CHECK_MESSAGE(Compile(std::string(SurfaceShaderCompiler::Template), error), error);
	CHECK(SurfaceShaderCompiler::FindIncludes(s_Path, "// #include \"No.glsl\"\n #  include \"A.glsl\"\n#if 0\n#include \"../B.glsl\"\n#endif\n#include \"../../Out.glsl\"\n#include <sys>\n#include \"open\n#define X \"y\"\n\"\n") == std::vector<std::string>{ "Assets/Shaders/A.glsl", "Assets/B.glsl" });
}

TEST_CASE("Materials hold a shader and its parameters")
{
	ClearAssetCache clear;
	TempProject project("ShaderMaterials");
	project.WriteFile("Assets/Rock.png", "stand-in");
	project.WriteFile("Assets/Water.bshader", std::string("#pragma param float Speed 1\n#pragma param vec2 Scroll\n#pragma param bool Foam\n#pragma param int Steps 3\n#pragma param texture Noise\n") + s_Minimal);
	const json file = { { "Version", 1 }, { "Shader", "Assets/Water.bshader" }, { "Parameters", { { "Speed", 0.1 }, { "Scroll", { 1, 2 } }, { "Foam", true }, { "Noise", "Assets/Rock.png" } } } };
	std::string error;
	const auto material = MaterialAsset::FromJson(file, error);
	REQUIRE_MESSAGE(material, error);
	CHECK(material->Shader == "Assets/Water.bshader");
	REQUIRE(material->Parameters.size() == 4);
	CHECK(material->Parameters[0].Name == "Foam");
	CHECK(MaterialAsset::GetTextures(*material) == std::vector<std::string>{ "Assets/Rock.png" });
	const auto written = MaterialAsset::ToJson(*material, false, error);
	REQUIRE_MESSAGE(written, error);
	CHECK((*written)["Shader"] == file["Shader"]);
	CHECK((*written)["Parameters"] == file["Parameters"]);
	// Asset references become UUIDs, and a move follows them.
	const auto encoded = MaterialAsset::ToJson(*material, true, error);
	REQUIRE_MESSAGE(encoded, error);
	CHECK((*encoded)["Shader"].is_object());
	CHECK((*encoded)["Parameters"]["Noise"].is_object());
	// A material without either keeps the file it had.
	CHECK_FALSE(MaterialAsset::ToJson(MaterialData{}, false, error)->contains("Shader"));

	const auto shader = AssetManager::GetShader("Assets/Water.bshader");
	REQUIRE(shader);
	CHECK(MaterialAsset::CheckParameters(*material, *shader).empty());
	const auto problem = [&](const json& parameters) {
		const auto changed = MaterialAsset::FromJson({ { "Version", 1 }, { "Shader", "Assets/Water.bshader" }, { "Parameters", parameters } }, error);
		REQUIRE_MESSAGE(changed, error);
		const auto problems = MaterialAsset::CheckParameters(*changed, *shader);
		REQUIRE(problems.size() == 1);
		return problems[0];
	};
	CHECK(Contains(problem({ { "Speed", { 1, 2 } } }), "Parameters.Speed must be a number"));
	CHECK(Contains(problem({ { "Speed", true } }), "Parameters.Speed must be a number"));
	CHECK(Contains(problem({ { "Scroll", 1 } }), "must be an array of 2 numbers"));
	CHECK(Contains(problem({ { "Foam", 1 } }), "must be true or false"));
	CHECK(Contains(problem({ { "Steps", 1.5 } }), "must be a whole number"));
	CHECK(Contains(problem({ { "Noise", 1 } }), "must be a texture reference"));
	CHECK(Contains(problem({ { "Speed", "Assets/Rock.png" } }), "must be a number"));
	CHECK(Contains(problem({ { "Sped", 1 } }), "declares no such parameter"));

	const auto rejected = [&](const json& fields) {
		json data = { { "Version", 1 } };
		data.update(fields);
		CHECK_FALSE(MaterialAsset::FromJson(data, error));
		return error;
	};
	CHECK(Contains(rejected({ { "Shader", "Assets/Rock.png" } }), "is not a .bshader file"));
	CHECK(Contains(rejected({ { "Parameters", { 1 } } }), "Parameters"));
	CHECK(Contains(rejected({ { "Parameters", { { "speed", 1 } } } }), "'speed' cannot name a parameter"));
	CHECK(Contains(rejected({ { "Parameters", { { "Speed", { 1 } } } } }), "Parameters.Speed"));
	CHECK(Contains(rejected({ { "Parameters", { { "Speed", nullptr } } } }), "Parameters.Speed"));
	CHECK(Contains(rejected({ { "Parameters", { { "Speed", 1e60 } } } }), "Parameters.Speed"));
	json many = json::object();
	for (size_t i = 0; i <= MaterialAsset::MaxParameters; i++)
		many["P" + std::to_string(i)] = 1;
	CHECK(Contains(rejected({ { "Parameters", many } }), "at most 24"));
}

TEST_CASE("AssetManager caches surface shaders and follows what they include")
{
	ClearAssetCache clear;
	TempProject project("ShaderCache");
	project.WriteFile("Assets/Wave.glsl", "float Wave() { return 0.5; }\n");
	const std::string key = project.WriteFile("Assets/Water.bshader", "#include \"Wave.glsl\"\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface) { surface.Roughness = Wave(); }\n");
	project.WriteFile("Assets/Water.bmaterial", R"({"Version":1,"Shader":"Assets/Water.bshader"})");
	const auto shader = AssetManager::GetShader(key);
	REQUIRE_MESSAGE(shader, AssetManager::GetError(key));
	CHECK(AssetManager::GetShader(key) == shader);
	CHECK_FALSE(AssetManager::IsLoading(key));
	REQUIRE(AssetManager::GetMaterial("Assets/Water.bmaterial"));

	// A used material keeps its shader; an unused one goes with it.
	uint64_t mark = AssetManager::MarkRequests();
	CHECK(AssetManager::ReleaseUnused({ "Assets/Water.bmaterial" }, mark).empty());
	mark = AssetManager::MarkRequests();
	CHECK(AssetManager::ReleaseUnused({}, mark) == std::vector<std::string>{ "Assets/Water.bmaterial", key });
	REQUIRE(AssetManager::GetShader(key));

	// A changed include compiles the shader again, also one that failed because of it.
	project.WriteFile("Assets/Wave.glsl", "float Wave() { return nope; }\n");
	CHECK(Contains(AssetManager::ReloadChanged({ "Assets/Wave.glsl" }), key));
	CHECK_FALSE(AssetManager::GetShader(key));
	CHECK(Contains(AssetManager::GetError(key), "Assets/Wave.glsl:1: 'nope'"));
	project.WriteFile("Assets/Wave.glsl", "float Wave() { return 0.25; }\n");
	CHECK(Contains(AssetManager::ReloadChanged({ "Assets/Wave.glsl" }), key));
	CHECK(AssetManager::GetShader(key));
	CHECK(AssetManager::ReloadChanged({ "Assets/Other.glsl" }).empty());

	// Requests do not wait, and publish later.
	AssetManager::Clear();
	AssetManager::RequestShader(key);
	AssetManager::WaitForLoads();
	CHECK(AssetManager::RequestShader(key));

	CHECK_FALSE(AssetManager::GetShader("Assets/Missing.bshader"));
	CHECK(Contains(AssetManager::GetError("Assets/Missing.bshader"), "cannot read"));
	CHECK_FALSE(AssetManager::GetShader("Assets/Wave.glsl"));
	CHECK(Contains(AssetManager::GetError("Assets/Wave.glsl"), "is not a surface shader"));
}

TEST_CASE("Project validation compiles surface shaders and checks parameters against them")
{
	ClearAssetCache clear;
	TempProject project("ShaderValidation");
	project.WriteFile("Assets/Good.bshader", std::string("#pragma param float Speed 1\n") + s_Minimal);
	project.WriteFile("Assets/Bad.bshader", "void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Albedo = nope;\n}\n");
	project.WriteFile("Assets/Good.bmaterial", R"({"Version":1,"Shader":"Assets/Good.bshader","Parameters":{"Speed":2}})");
	project.WriteFile("Assets/Mismatch.bmaterial", R"({"Version":1,"Shader":"Assets/Good.bshader","Parameters":{"Speed":[1,2]}})");
	project.WriteFile("Assets/Missing.bmaterial", R"({"Version":1,"Shader":"Assets/Gone.bshader","Parameters":{"Noise":"Assets/Gone.png"}})");
	project.WriteFile("Assets/Alone.bmaterial", R"({"Version":1,"Parameters":{"Speed":2}})");
	Scene scene("Scene");
	const auto add = [&](const char* name, const char* material, const char* parameter) {
		auto& component = scene.CreateEntity(name).AddComponent<MaterialComponent>();
		component.Material = material;
		component.Parameters = { { parameter, glm::vec4(3.0f) } };
	};
	add("Fine", "Assets/Good.bmaterial", "Speed");
	add("Typo", "Assets/Good.bmaterial", "Sped");
	add("Plain", "Assets/Alone.bmaterial", "Speed");
	add("Inline", "", "Speed");
	std::string error;
	REQUIRE_MESSAGE(SceneSerializer::SaveScene(scene, Project::ResolvePath("Assets/Scene.bscene"), error), error);
	const auto report = ValidateProject(*Project::GetActive());
	const auto has = [&](const std::string& file, const std::string& text, ValidationSeverity severity) {
		return std::ranges::any_of(report.GetIssues(), [&](const ValidationIssue& issue) { return issue.File == file && issue.Severity == severity && Contains(issue.Message, text); });
	};
	const auto clean = [&](const std::string& file) { return std::ranges::none_of(report.GetIssues(), [&](const ValidationIssue& issue) { return issue.File == file; }); };
	CHECK(clean("Assets/Good.bshader"));
	CHECK(clean("Assets/Good.bmaterial"));
	CHECK(has("Assets/Bad.bshader", "does not compile: Assets/Bad.bshader:3: 'nope' : undeclared identifier", ValidationSeverity::Error));
	CHECK(has("Assets/Mismatch.bmaterial", "Parameters.Speed must be a number", ValidationSeverity::Error));
	CHECK(has("Assets/Missing.bmaterial", "Shader references the missing file 'Assets/Gone.bshader'", ValidationSeverity::Error));
	CHECK(has("Assets/Missing.bmaterial", "Parameters.Noise references the missing file 'Assets/Gone.png'", ValidationSeverity::Error));
	CHECK(has("Assets/Alone.bmaterial", "without a Shader", ValidationSeverity::Warning));
	CHECK(has("Assets/Scene.bscene", "the Material parameter 'Sped' of 'Typo' does nothing", ValidationSeverity::Warning));
	CHECK(has("Assets/Scene.bscene", "Parameters of 'Plain' do nothing", ValidationSeverity::Warning));
	CHECK(has("Assets/Scene.bscene", "Parameters of 'Inline' do nothing", ValidationSeverity::Warning));
	CHECK(std::ranges::none_of(report.GetIssues(), [](const ValidationIssue& issue) { return Contains(issue.Message, "'Fine'"); }));
}

TEST_CASE("Shader commands: asset.write refuses what does not compile, shader.info describes, moves follow")
{
	ClearAssetCache clear;
	TempProject project("ShaderCommands");
	CommandRegistry registry;
	RegisterBuiltinCommands(registry);
	AutomationSession session;
	const std::string bad = "void SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Albedo = nope;\n}\n";
	CHECK(Contains(RunError(registry, session, "asset.write", { { "path", "Assets/Water.bshader" }, { "content", bad } }), "the shader does not compile: Assets/Water.bshader:3: 'nope'"));
	CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/Water.bshader")));
	Run(registry, session, "asset.write", { { "path", "Assets/Lib.glsl" }, { "content", "float One() { return 1.0; }\n" } });
	Run(registry, session, "asset.write", { { "path", "Assets/Water.bshader" }, { "content", std::string("#include \"Lib.glsl\"\n#pragma param float Speed 1.5\n#pragma param bool Foam true\n#pragma param color Tint 1 0.5 0 1\n#pragma param color_texture Detail black\n#pragma lighting unlit\n") + s_Minimal } });
	const json info = Run(registry, session, "shader.info", { { "path", "Assets/Water.bshader" } });
	CHECK(info["lighting"] == "unlit");
	CHECK(info["parameters"] == json{ { { "name", "Speed" }, { "type", "float" }, { "default", 1.5 } }, { { "name", "Foam" }, { "type", "bool" }, { "default", true } }, { { "name", "Tint" }, { "type", "color" }, { "default", { 1.0, 0.5, 0.0, 1.0 } } } });
	CHECK(info["textures"] == json::array({ { { "name", "Detail" }, { "type", "color_texture" }, { "default", "black" } } }));
	CHECK(info["includes"] == json{ "Assets/Lib.glsl" });
	CHECK(Contains(RunError(registry, session, "shader.info", { { "path", "Assets/Lib.glsl" } }), "is not a surface shader"));
	CHECK(Contains(RunError(registry, session, "shader.info", { { "path", "Assets/None.bshader" } }), "cannot read"));

	const json material = Run(registry, session, "asset.write", { { "path", "Assets/Water.bmaterial" }, { "content", R"({"Version":1,"Shader":"Assets/Water.bshader","Parameters":{"Speed":true}})" } });
	REQUIRE(material.contains("warnings"));
	CHECK(Contains(material["warnings"].dump(), "Parameters.Speed must be a number"));
	const json loaded = Run(registry, session, "asset.preload", { { "paths", { "Assets/Water.bmaterial" } }, { "wait", true } });
	CHECK(std::ranges::any_of(loaded, [](const json& entry) { return entry["path"] == "Assets/Water.bshader" && entry["status"] == "ready"; }));

	// The preview depends on the shader and on what it includes.
	const auto dependencies = ThumbnailCache(project.GetDirectory()).GetDependencies("Assets/Water.bmaterial");
	CHECK(Contains(dependencies, std::string("Assets/Water.bshader")));
	CHECK(Contains(dependencies, std::string("Assets/Lib.glsl")));

	// An open draft shows both fields and follows the move of its shader, as the file does.
	MaterialAssetDraft draft;
	std::string error;
	REQUIRE_MESSAGE(draft.Load("Assets/Water.bmaterial", error), error);
	Run(registry, session, "asset.move", { { "from", "Assets/Water.bshader" }, { "to", "Assets/Shaders/Sea.bshader" } });
	draft.OnAssetMoved("Assets/Water.bshader", "Assets/Shaders/Sea.bshader");
	CHECK(draft.GetData()["Shader"] == "Assets/Shaders/Sea.bshader");
	CHECK_FALSE(draft.IsDirty());
	CHECK(AssetManager::GetMaterial("Assets/Water.bmaterial")->Shader == "Assets/Shaders/Sea.bshader");
	CHECK(MaterialAssetDraft::ToEditable(MaterialData{})["Parameters"] == json::object());
}

TEST_CASE("Material components override shader parameters by unique names")
{
	Scene scene;
	Entity entity = scene.CreateEntity("Water");
	std::string error;
	REQUIRE_MESSAGE(ComponentRegistry::AddOrPatch(entity, "Material", { { "Parameters", { { { "Name", "Speed" }, { "Value", { 2, 0, 0, 0 } } } } } }, error), error);
	CHECK(entity.GetComponent<MaterialComponent>().Parameters == std::vector<MaterialParameterValue>{ { "Speed", { 2, 0, 0, 0 } } });
	const auto rejects = [&](const json& parameters, const char* text) {
		CHECK_FALSE(ComponentRegistry::AddOrPatch(entity, "Material", { { "Parameters", parameters } }, error));
		CHECK_MESSAGE(Contains(error, text), error);
	};
	rejects({ { { "Name", "" } } }, "must have 1 to 64 bytes");
	rejects({ { { "Name", "A" } }, { { "Name", "A" } } }, "already used");
	CHECK(entity.GetComponent<MaterialComponent>().Parameters.size() == 1);

	// A property animation reaches one by its name.
	REQUIRE_MESSAGE(ComponentRegistry::AddOrPatch(entity, "PropertyAnimation", { { "Duration", 1 }, { "Tracks", { { { "Component", "Material" }, { "Field", "Parameters[Speed].Value" }, { "Keys", { { { "Time", 0 }, { "Value", { 0, 0, 0, 0 } } }, { { "Time", 1 }, { "Value", { 4, 0, 0, 0 } } } } } } } } }, error), error);
	scene.OnRuntimeStart();
	for (int frame = 0; frame < 30; frame++)
		scene.OnUpdate(1.0f / 60.0f);
	CHECK(entity.GetComponent<MaterialComponent>().Parameters[0].Value.x == doctest::Approx(2.0f).epsilon(0.05));
	scene.OnRuntimeStop();
}

TEST_CASE("The shaders in Docs/CustomShaders.md compile")
{
	auto text = FileSystem::ReadTextFile(std::filesystem::path(SUEVITE_SOURCE_DIR) / "Docs" / "CustomShaders.md");
	REQUIRE(text);
	// A checkout on Windows has CRLF line ends.
	std::erase(*text, '\r');
	const std::string open = "```glsl\n";
	size_t compiled = 0;
	for (size_t begin = text->find(open); begin != std::string::npos; begin = text->find(open, begin))
	{
		begin += open.size();
		std::string error;
		const std::string shader = text->substr(begin, text->find("```", begin) - begin);
		CHECK_MESSAGE(Compile(shader, error), error);
		CHECK_MESSAGE(Compile(WithCrlf(shader), error), error);
		compiled++;
	}
	CHECK(compiled == 2);
	std::string error;
	CHECK_MESSAGE(Compile("#pragma param texture MyNormals normal\nvoid SurfaceMain(SurfaceInput fragment, inout Surface surface)\n{\n\tsurface.Normal = ApplyNormalMap(fragment, texture(MyNormals, fragment.UV).xyz, 1.0);\n\tsurface.Emissive = EvaluateLight(surface.Normal, fragment.ViewDirection, vec3(0, 1, 0), vec3(1), surface.Albedo, 0.0, 0.5, FresnelSchlick(0.5, vec3(0.04)));\n}\n", error), error);
}
