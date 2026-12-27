#pragma once

#include <cstdint>
#include <string_view>

// No Tracy dependency, data collection or argument evaluation in ordinary builds.
#if defined(SUEVITE_PROFILE) && !defined(SV_DIST)
	#include <tracy/Tracy.hpp>

	#include <cstring>
	#include <optional>
	#define SV_PROFILE_SCOPE(name) ZoneScopedN(name)
	#define SV_PROFILE_FRAME() FrameMark
	#define SV_PROFILE_THREAD(name) tracy::SetThreadName(name)
#else
	#define SV_PROFILE_SCOPE(name) static_cast<void>(0)
	#define SV_PROFILE_FRAME() static_cast<void>(0)
	#define SV_PROFILE_THREAD(name) static_cast<void>(0)
#endif

namespace Suevite {

	// A zone named at run time, for what SV_PROFILE_SCOPE's literals cannot name (a script's callback). It lasts from Begin until
	// destruction. Ask IsRecording before making the name: it is false in ordinary builds and while no profiler is connected.
	class ProfileZone
	{
	public:
#if defined(SUEVITE_PROFILE) && !defined(SV_DIST)
		static bool IsRecording() { return TracyIsConnected; }
		void Begin(std::string_view name) { m_Zone.emplace(TracyLine, TracyFile, std::strlen(TracyFile), "Lua", size_t(3), name.data(), name.size(), int32_t(-1)); }

	private:
		std::optional<tracy::ScopedZone> m_Zone;
#else
		static constexpr bool IsRecording() { return false; }
		void Begin(std::string_view) {}
#endif
	};

}
