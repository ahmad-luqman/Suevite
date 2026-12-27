#pragma once

#include <span>
#include <string_view>

namespace Suevite {

	// The engine's GLSL that surface shaders are compiled into, embedded at build time (cmake/ShaderSources.cmake): the mesh
	// passes' fragment shaders and the shared headers.
	namespace ShaderSources {

		struct File
		{
			// The file name alone ("Pick.frag", "Material.glsl"), as #include names it.
			std::string_view Name;
			std::string_view Text;
		};
		std::span<const File> GetFiles();
		// Empty when there is no such file.
		std::string_view Find(std::string_view name);

	}

}
