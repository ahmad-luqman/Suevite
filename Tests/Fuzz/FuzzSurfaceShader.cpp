// Surface shader files come with projects. The engine reads their declarations and includes itself (glslang, which reads
// the rest, is fuzzed by its own project): neither may crash, and what is accepted must stay within the limits the
// renderer relies on.
#include "FuzzCommon.h"

#include <Suevite/Asset/SurfaceShader.h>

#include <cmath>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	using namespace Suevite;
	SueviteFuzz::Init();
	const auto text = SueviteFuzz::AsText(data, size);
	for (const std::string& include : SurfaceShaderCompiler::FindIncludes("Assets/Shaders/Fuzz.bshader", text))
		if (!include.starts_with("Assets/") || include.find("..") == 0 || include.find("/../") != std::string::npos)
			std::abort();
	std::string error;
	const auto parsed = SurfaceShaderCompiler::ParseDeclarations(text, error);
	if (!parsed)
	{
		if (error.empty())
			std::abort();
		return 0;
	}
	const SurfaceShader& shader = *parsed;
	if (shader.Parameters.size() > SurfaceShader::MaxParameters || shader.Textures.size() > SurfaceShader::MaxTextures)
		std::abort();
	for (const SurfaceShader::Parameter& parameter : shader.Parameters)
	{
		if (!SurfaceShaderCompiler::IsParameterName(parameter.Name) || shader.FindParameter(parameter.Name) != &parameter || shader.FindTexture(parameter.Name))
			std::abort();
		for (int i = 0; i < 4; i++)
			if (!std::isfinite(parameter.Default[i]))
				std::abort();
	}
	return 0;
}
