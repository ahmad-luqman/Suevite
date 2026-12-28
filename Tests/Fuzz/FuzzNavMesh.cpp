// A navigation mesh (.bnavmesh, Asset/NavMeshData), as a scene's NavMesh loads it. What parses must write back the same bytes, and
// Detour, which checks nothing itself, must take it and answer.
#include "FuzzCommon.h"

#include <Suevite/Asset/NavMeshData.h>
#include <Suevite/Math/Random.h>
#include <Suevite/Navigation/NavMeshSurface.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	using namespace Suevite;
	SueviteFuzz::Init();
	std::string error;
	auto mesh = NavMeshData::Parse({ data, size }, error);
	if (!mesh)
		return 0;
	if (!std::ranges::equal(mesh->Serialize(), std::span(data, size)))
		std::abort();
	const Ref<NavMeshSurface> surface = NavMeshSurface::Create(CreateRef<const NavMeshData>(std::move(*mesh)));
	if (!surface)
		return 0;
	Random random;
	const NavMeshSurface::Point from = surface->GetRandomPoint(random), to = surface->GetRandomPoint(random);
	surface->FindPath(from, to);
	surface->Raycast(from, to.Position);
	surface->GetRandomPoint(from, 5.0f, random);
	surface->FindNearest(glm::vec3(0.0f), 5.0f);
	return 0;
}
