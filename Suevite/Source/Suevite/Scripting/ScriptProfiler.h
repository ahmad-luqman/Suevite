#pragma once

#include "Suevite/Core/Base.h"
#include "Suevite/Core/Profiler.h"

#include <nlohmann/json.hpp>
#include <sol/forward.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Suevite {

	class ScriptOwnerScope;

	// Time spent in one callback of one script, over a number of frames.
	struct ScriptProfileRow
	{
		// The script whose code the call belongs to ("Assets/Scripts/Player.lua", "module 'Assets.Scripts.Util'", "console").
		std::string Script;
		// "OnUpdate", "timer", "event 'Died'".
		std::string Callback;
		// Where the function is defined ("Assets/Scripts/Player.lua:12"), which tells one timer from another.
		std::string Function;
		uint64_t Calls = 0;
		// With what the call ran in turn (handlers of an event it emitted), and without it. Bindings count in both.
		double TotalMilliseconds = 0.0;
		double SelfMilliseconds = 0.0;
		double MaxMilliseconds = 0.0;
	};

	struct ScriptProfile
	{
		uint32_t Frames = 0;
		// All time in scripts: the sum of the rows' self times.
		double Milliseconds = 0.0;
		// Largest self time first.
		std::vector<ScriptProfileRow> Rows;
	};

	// Measures the calls a ScriptEngine makes into Lua (ScriptCallTimer). Off unless something reads it, as two clock reads and a
	// lookup per call add up over thousands of entities. Main thread only, like scripts.
	class ScriptProfiler
	{
	public:
		// Who reads the measurements. One process has one editor or CLI, so these are set for every session, running or to come.
		enum class Reader : uint8_t
		{
			// script.profile: totals since it was turned on, Reset or play started.
			Command,
			// The statistics overlay: averages of the last RecentFrames frames.
			Overlay
		};
		static void SetEnabled(Reader reader, bool enabled);
		static bool IsEnabled(Reader reader);
		static bool IsEnabled() { return s_Readers != 0; }

		static constexpr uint32_t RecentFrames = 60;
		// Distinct rows kept; what comes after them counts as one row, "(other)".
		static constexpr size_t MaxRows = 1024;

		// A frame starts with the engine's Update and includes the callbacks that follow it (physics, OnLateUpdate).
		void BeginFrame();
		// Never while a script runs.
		void Reset();
		// Time the running calls did not take: a debugger held them.
		void Exclude(std::chrono::nanoseconds time);
		ScriptProfile GetTotals() const;
		// Null until RecentFrames frames ran with the overlay reading.
		const std::optional<ScriptProfile>& GetRecent() const { return m_Recent; }

	private:
		// Views, so a call that has a row allocates nothing.
		struct Key
		{
			std::string_view Script;
			std::string_view Callback;
			std::string_view Detail;
			std::string_view Source;
			int Line = 0;

			bool operator==(const Key&) const = default;
		};
		struct KeyHash
		{
			size_t operator()(const Key& key) const;
		};
		struct Time
		{
			uint64_t Calls = 0;
			std::chrono::nanoseconds Total{};
			std::chrono::nanoseconds Self{};
			std::chrono::nanoseconds Max{};
		};
		struct Row
		{
			// What the row's key views.
			std::string Script;
			std::string Callback;
			std::string Detail;
			std::string Source;
			// Calls of this row running now: only the outermost adds to Total, or a handler emitting its own event would count twice.
			uint32_t Active = 0;
			Time Totals;
			Time Recent;
		};

		Row& FindRow(const Key& key);
		ScriptProfile Collect(Time Row::* time, uint32_t frames) const;

		static uint8_t s_Readers;
		// Rows keep their address: running timers point to them.
		std::unordered_map<Key, Scope<Row>, KeyHash> m_Rows;
		uint32_t m_TotalFrames = 0;
		uint32_t m_FramesSinceRecent = 0;
		std::optional<ScriptProfile> m_Recent;
		class ScriptCallTimer* m_Current = nullptr;

		friend class ScriptCallTimer;
	};

	// Times one call into Lua, from inside the call's ScriptOwnerScope to the end of its own, for ScriptProfiler and, in builds
	// with SUEVITE_PROFILE, as a Tracy zone. Costs a comparison while nobody reads either.
	class ScriptCallTimer
	{
	public:
		// `detail` completes a callback's name, as an event's does. `script`: whose code runs; empty asks the host for the owner's.
		ScriptCallTimer(const ScriptOwnerScope& scope, std::string_view callback, const sol::protected_function& function, std::string_view detail = {}, std::string_view script = {});
		~ScriptCallTimer();

		ScriptCallTimer(const ScriptCallTimer&) = delete;
		ScriptCallTimer& operator=(const ScriptCallTimer&) = delete;

	private:
		ScriptProfiler* m_Profiler = nullptr;
		ScriptProfiler::Row* m_Row = nullptr;
		ScriptCallTimer* m_Parent = nullptr;
		std::chrono::steady_clock::time_point m_Start;
		std::chrono::nanoseconds m_Nested{};
		ProfileZone m_Zone;

		friend class ScriptProfiler;
	};

	// {frames, ms, msPerFrame, scripts, callbacks} (see script.profile), with at most `limit` callbacks; `omitted` counts the rest.
	nlohmann::json ScriptProfileToJson(const ScriptProfile& profile, size_t limit);

}
