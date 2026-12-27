#include "Suevite/Scripting/ScriptProfiler.h"

#include "Suevite/Core/Assert.h"
#include "Suevite/Scripting/ScriptGlue.h"

#include <sol/sol.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <functional>
#include <map>
#include <tuple>
#include <utility>

namespace Suevite {

	namespace {

		constexpr const char* OtherRows = "(other)";
		constexpr const char* ConsoleScript = "console";

		double ToMilliseconds(std::chrono::nanoseconds time)
		{
			return std::chrono::duration<double, std::milli>(time).count();
		}

		uint8_t ReaderBit(ScriptProfiler::Reader reader)
		{
			return static_cast<uint8_t>(1u << static_cast<uint8_t>(reader));
		}

	}

	uint8_t ScriptProfiler::s_Readers = 0;

	void ScriptProfiler::SetEnabled(Reader reader, bool enabled)
	{
		const uint8_t bit = ReaderBit(reader);
		s_Readers = static_cast<uint8_t>(enabled ? s_Readers | bit : s_Readers & ~bit);
	}

	bool ScriptProfiler::IsEnabled(Reader reader)
	{
		return (s_Readers & ReaderBit(reader)) != 0;
	}

	size_t ScriptProfiler::KeyHash::operator()(const Key& key) const
	{
		const std::hash<std::string_view> hash;
		size_t result = static_cast<size_t>(key.Line);
		for (const std::string_view part : { key.Script, key.Callback, key.Detail, key.Source })
			result = result * 1099511628211u ^ hash(part);
		return result;
	}

	void ScriptProfiler::BeginFrame()
	{
		if (IsEnabled(Reader::Command))
			m_TotalFrames++;
		if (!IsEnabled(Reader::Overlay))
		{
			// What it measured before it was hidden must not show as current.
			if (m_FramesSinceRecent != 0 || m_Recent)
			{
				m_FramesSinceRecent = 0;
				m_Recent.reset();
				for (auto& [key, row] : m_Rows)
					row->Recent = {};
			}
			return;
		}
		if (m_FramesSinceRecent == RecentFrames)
		{
			m_Recent = Collect(&Row::Recent, RecentFrames);
			m_FramesSinceRecent = 0;
			for (auto& [key, row] : m_Rows)
				row->Recent = {};
		}
		m_FramesSinceRecent++;
	}

	void ScriptProfiler::Reset()
	{
		SV_CORE_ASSERT(!m_Current, "the running calls point to the rows");
		m_Rows.clear();
		m_TotalFrames = 0;
		m_FramesSinceRecent = 0;
		m_Recent.reset();
	}

	void ScriptProfiler::Exclude(std::chrono::nanoseconds time)
	{
		for (ScriptCallTimer* timer = m_Current; timer; timer = timer->m_Parent)
			timer->m_Start += std::chrono::duration_cast<std::chrono::steady_clock::duration>(time);
	}

	ScriptProfiler::Row& ScriptProfiler::FindRow(const Key& key)
	{
		if (const auto it = m_Rows.find(key); it != m_Rows.end())
			return *it->second;
		if (m_Rows.size() >= MaxRows && key.Script != OtherRows)
			return FindRow({ .Script = OtherRows });
		auto row = CreateScope<Row>();
		row->Script = key.Script;
		row->Callback = key.Callback;
		row->Detail = key.Detail;
		row->Source = key.Source;
		const Key owned{ row->Script, row->Callback, row->Detail, row->Source, key.Line };
		return *m_Rows.emplace(owned, std::move(row)).first->second;
	}

	ScriptProfile ScriptProfiler::Collect(Time Row::* time, uint32_t frames) const
	{
		ScriptProfile profile{ .Frames = frames };
		for (const auto& [key, row] : m_Rows)
		{
			const Time& measured = (*row).*time;
			if (measured.Calls == 0)
				continue;
			profile.Rows.push_back({
				.Script = row->Script,
				.Callback = row->Detail.empty() ? row->Callback : fmt::format("{} '{}'", row->Callback, row->Detail),
				// A file's top level has no line of its own.
				.Function = key.Line > 0 ? fmt::format("{}:{}", row->Source, key.Line) : row->Source,
				.Calls = measured.Calls,
				.TotalMilliseconds = ToMilliseconds(measured.Total),
				.SelfMilliseconds = ToMilliseconds(measured.Self),
				.MaxMilliseconds = ToMilliseconds(measured.Max),
			});
			profile.Milliseconds += profile.Rows.back().SelfMilliseconds;
		}
		// The names break ties, as the map's order is no order.
		std::ranges::sort(profile.Rows, [](const ScriptProfileRow& a, const ScriptProfileRow& b) {
			return std::tie(b.SelfMilliseconds, a.Script, a.Callback, a.Function) < std::tie(a.SelfMilliseconds, b.Script, b.Callback, b.Function);
		});
		return profile;
	}

	ScriptProfile ScriptProfiler::GetTotals() const
	{
		return Collect(&Row::Totals, m_TotalFrames);
	}

	ScriptCallTimer::ScriptCallTimer(const ScriptOwnerScope& scope, std::string_view callback, const sol::protected_function& function, std::string_view detail, std::string_view script)
	{
		ScriptContext& context = scope.m_Context;
		const bool zone = ProfileZone::IsRecording();
		// No host: reading a script's properties outside play.
		if (!context.Host || (!ScriptProfiler::IsEnabled() && !zone))
			return;

		lua_Debug info{};
		function.push();
		lua_getinfo(function.lua_state(), ">S", &info);
		// A chunk's name is its file after '@'; code given as text is named by its beginning, which short_src tidies.
		const std::string_view source = info.source[0] == '@' ? std::string_view(info.source).substr(1) : std::string_view(info.short_src);
		if (script.empty())
			script = context.Host->GetOwnerScript(scope.m_Owner);
		if (script.empty())
			script = info.source[0] == '@' ? source : std::string_view(ConsoleScript);
		if (zone)
			m_Zone.Begin(fmt::format("{} {}{}{}", script, callback, detail.empty() ? "" : " ", detail));
		if (!ScriptProfiler::IsEnabled())
			return;

		m_Profiler = &context.Profiler;
		m_Row = &m_Profiler->FindRow({ script, callback, detail, source, info.linedefined });
		m_Row->Active++;
		m_Parent = std::exchange(m_Profiler->m_Current, this);
		m_Start = std::chrono::steady_clock::now();
	}

	ScriptCallTimer::~ScriptCallTimer()
	{
		if (!m_Profiler)
			return;
		const std::chrono::nanoseconds elapsed = std::chrono::steady_clock::now() - m_Start;
		m_Profiler->m_Current = m_Parent;
		if (m_Parent)
			m_Parent->m_Nested += elapsed;
		const bool outermost = --m_Row->Active == 0;
		const auto add = [&](ScriptProfiler::Time& time) {
			time.Calls++;
			time.Self += elapsed - m_Nested;
			time.Max = std::max(time.Max, elapsed);
			if (outermost)
				time.Total += elapsed;
		};
		if (ScriptProfiler::IsEnabled(ScriptProfiler::Reader::Command))
			add(m_Row->Totals);
		if (ScriptProfiler::IsEnabled(ScriptProfiler::Reader::Overlay))
			add(m_Row->Recent);
	}

	nlohmann::json ScriptProfileToJson(const ScriptProfile& profile, size_t limit)
	{
		const double frames = std::max(profile.Frames, 1u);
		struct ScriptTime
		{
			uint64_t Calls = 0;
			double Milliseconds = 0.0;
		};
		std::map<std::string, ScriptTime> times;
		nlohmann::json callbacks = nlohmann::json::array();
		for (const ScriptProfileRow& row : profile.Rows)
		{
			ScriptTime& script = times[row.Script];
			script.Calls += row.Calls;
			script.Milliseconds += row.SelfMilliseconds;
			if (callbacks.size() < limit)
				callbacks.push_back({ { "script", row.Script }, { "callback", row.Callback }, { "function", row.Function }, { "calls", row.Calls }, { "totalMs", row.TotalMilliseconds }, { "selfMs", row.SelfMilliseconds }, { "selfMsPerFrame", row.SelfMilliseconds / frames }, { "maxMs", row.MaxMilliseconds } });
		}
		std::vector<std::pair<std::string, ScriptTime>> sorted(times.begin(), times.end());
		std::ranges::stable_sort(sorted, [](const auto& a, const auto& b) { return a.second.Milliseconds > b.second.Milliseconds; });
		nlohmann::json scripts = nlohmann::json::array();
		for (const auto& [name, time] : sorted)
			scripts.push_back({ { "script", name }, { "calls", time.Calls }, { "selfMs", time.Milliseconds }, { "selfMsPerFrame", time.Milliseconds / frames } });
		return { { "frames", profile.Frames }, { "ms", profile.Milliseconds }, { "msPerFrame", profile.Milliseconds / frames }, { "scripts", std::move(scripts) }, { "omitted", profile.Rows.size() - callbacks.size() }, { "callbacks", std::move(callbacks) } };
	}

}
