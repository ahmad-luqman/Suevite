// The picture of a reflection probe (.breflection, Asset/ReflectionCubemap), as a scene's probes load it. What parses must write
// back the same bytes. Every file has 2 MB, which no fuzzer finds: the input is the header and the texels that repeat after it.
#include "FuzzCommon.h"

#include <Suevite/Asset/ReflectionCubemap.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	SueviteFuzz::Init();
	constexpr size_t HeaderSize = 36;
	std::string error;
	Suevite::ReflectionCubemap::Parse({ data, size }, error);
	// Only a file whose length alone is wrong is worth making whole.
	if (size <= HeaderSize || error.find("bytes instead of") == std::string::npos)
		return 0;
	std::vector<uint8_t> file(data, data + size);
	file.resize(std::max(size, HeaderSize + Suevite::ReflectionCubemap::GetTexelCount() * 4));
	for (size_t i = size; i < file.size(); i++)
		file[i] = file[i - (size - HeaderSize)];
	const auto cubemap = Suevite::ReflectionCubemap::Parse(file, error);
	if (cubemap && !std::ranges::equal(cubemap->Serialize(), file))
		std::abort();
	return 0;
}
