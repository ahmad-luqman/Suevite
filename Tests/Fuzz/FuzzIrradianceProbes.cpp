// Baked light (.bprobes, Asset/IrradianceProbes), as a scene's volumes load it. What parses must write back the same bytes.
#include "FuzzCommon.h"

#include <Suevite/Asset/IrradianceProbes.h>

#include <algorithm>
#include <cstdlib>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	SueviteFuzz::Init();
	std::string error;
	const auto probes = Suevite::IrradianceProbes::Parse({ data, size }, error);
	if (probes && !std::ranges::equal(probes->Serialize(), std::span(data, size)))
		std::abort();
	return 0;
}
