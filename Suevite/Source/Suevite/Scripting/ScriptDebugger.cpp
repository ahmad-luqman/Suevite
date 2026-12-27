#include "Suevite/Scripting/ScriptDebugger.h"

#include "Suevite/Core/Assert.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/TextEncoding.h"
#include "Suevite/Project/Project.h"
#include "Suevite/Scripting/LuaInternals.h"
#include "Suevite/Scripting/ScriptErrorText.h"
#include "Suevite/Scripting/ScriptGlue.h"
#include "Suevite/Scripting/ScriptTasks.h"

#include <sol/sol.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <new>
#include <set>
#include <tuple>
#include <utility>

namespace Suevite {

	namespace {

		constexpr int EvaluationHookPeriod = 1000;
		constexpr const char* ConsoleChunk = "=(debugger)";
		constexpr const char* MetatableName = "[metatable]";

		// What the evaluation running now may still spend; null outside one.
		int* s_EvaluationBudget = nullptr;

		// Of the threads that evaluated code makes. Holds no C++ object: raising longjmps out of it.
		void OnEvaluation(lua_State* thread, lua_Debug*)
		{
			// A coroutine that evaluated code made has outlived it, and is the script's now.
			if (!ScriptDebugger::ChargeEvaluation(thread, lua_gethookcount(thread)))
				ScriptCallBudget::Get(thread).ApplyHook(thread);
		}

		// How many of the thread's calls are active.
		int GetDepth(lua_State* thread)
		{
			lua_Debug info;
			int low = 0;
			int high = 1;
			while (lua_getstack(thread, high - 1, &info))
			{
				low = high;
				high *= 2;
			}
			while (high - low > 1)
			{
				const int middle = low + (high - low) / 2;
				(lua_getstack(thread, middle - 1, &info) ? low : high) = middle;
			}
			return low;
		}

		// As it would be written in Lua, so any bytes make valid UTF-8.
		std::string Quote(std::string_view text)
		{
			std::string result = "\"";
			while (!text.empty())
			{
				if (result.size() > ScriptDebugger::MaxStringLength)
					return result + "\"...";
				const size_t length = TextEncoding::Utf8SequenceLength(text, 0);
				const char character = text.front();
				if (character == '"' || character == '\\')
					result.append("\\").push_back(character);
				else if (character == '\n')
					result += "\\n";
				else if (character == '\t')
					result += "\\t";
				else if (length == 0 || static_cast<unsigned char>(character) < ' ' || character == '\x7F')
					result += fmt::format("\\{:03}", static_cast<unsigned char>(character));
				else
					result += text.substr(0, length);
				text.remove_prefix(std::max<size_t>(length, 1));
			}
			return result + "\"";
		}

		bool IsIdentifier(std::string_view text)
		{
			constexpr std::string_view Keywords[] = { "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while" };
			const auto isLetter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
			return !text.empty() && isLetter(text.front()) && std::ranges::all_of(text, [&](char c) { return isLetter(c) || (c >= '0' && c <= '9'); }) && std::ranges::find(Keywords, text) == std::end(Keywords);
		}

		std::string_view Trim(std::string_view text)
		{
			constexpr const char* Blank = " \t\r\n";
			const size_t start = text.find_first_not_of(Blank);
			return start == std::string_view::npos ? std::string_view() : text.substr(start, text.find_last_not_of(Blank) - start + 1);
		}

		// Names in parentheses are Lua's own temporaries; a vararg function's extra arguments are worth showing.
		bool IsVariable(const char* name)
		{
			return name[0] != '(' && name[0] != '\0';
		}

		// A frame's variables, for code evaluated in it. The functions below run inside that code and may raise errors.
		struct EvaluationScope
		{
			lua_State* Thread = nullptr;
			int Level = 0;
		};

		// The number of the frame's visible local of that name (the last one declared), or 0.
		int FindLocal(lua_State* thread, const lua_Debug& frame, const char* wanted)
		{
			int found = 0;
			for (int i = 1; const char* name = lua_getlocal(thread, &frame, i); i++)
			{
				lua_pop(thread, 1);
				if (std::strcmp(name, wanted) == 0)
					found = i;
			}
			return found;
		}

		// Pushes the frame's function on `state`, then looks for its upvalue of that name: its number, or 0.
		int PushFunctionAndFindUpvalue(lua_State* state, lua_State* thread, lua_Debug& frame, const char* wanted)
		{
			lua_getinfo(thread, "f", &frame);
			lua_xmove(thread, state, 1);
			for (int i = 1; const char* name = lua_getupvalue(state, -1, i); i++)
			{
				lua_pop(state, 1);
				if (std::strcmp(name, wanted) == 0)
					return i;
			}
			return 0;
		}

		// (environment, name): upvalues are the EvaluationScope and the globals.
		int ReadScopeVariable(lua_State* state)
		{
			const auto* scope = static_cast<const EvaluationScope*>(lua_touserdata(state, lua_upvalueindex(1)));
			if (lua_Debug frame; scope->Thread && lua_type(state, 2) == LUA_TSTRING && lua_getstack(scope->Thread, scope->Level, &frame))
			{
				const char* name = lua_tostring(state, 2);
				if (const int local = FindLocal(scope->Thread, frame, name); local != 0)
				{
					lua_getlocal(scope->Thread, &frame, local);
					lua_xmove(scope->Thread, state, 1);
					return 1;
				}
				if (const int upvalue = PushFunctionAndFindUpvalue(state, scope->Thread, frame, name); upvalue != 0)
				{
					lua_getupvalue(state, -1, upvalue);
					return 1;
				}
				lua_settop(state, 2);
			}
			lua_gettable(state, lua_upvalueindex(2));
			return 1;
		}

		// (environment, name, value)
		int WriteScopeVariable(lua_State* state)
		{
			const auto* scope = static_cast<const EvaluationScope*>(lua_touserdata(state, lua_upvalueindex(1)));
			if (lua_Debug frame; scope->Thread && lua_type(state, 2) == LUA_TSTRING && lua_getstack(scope->Thread, scope->Level, &frame))
			{
				const char* name = lua_tostring(state, 2);
				if (const int local = FindLocal(scope->Thread, frame, name); local != 0)
				{
					lua_xmove(state, scope->Thread, 1);
					lua_setlocal(scope->Thread, &frame, local);
					return 0;
				}
				if (const int upvalue = PushFunctionAndFindUpvalue(state, scope->Thread, frame, name); upvalue != 0)
				{
					lua_pushvalue(state, 3);
					lua_setupvalue(state, -2, upvalue);
					return 0;
				}
				lua_settop(state, 3);
			}
			lua_settable(state, lua_upvalueindex(2));
			return 0;
		}

		int ConvertToText(lua_State* state)
		{
			luaL_tolstring(state, 1, nullptr);
			return 1;
		}

	}

	class ScriptDebugger::Inspection
	{
	public:
		Inspection(const State& state, lua_State* stoppedThread, int stoppedLevel)
			: Owner(state)
			, StoppedThread(stoppedThread)
			, StoppedLevel(stoppedLevel)
			, Lua(lua_newthread(stoppedThread))
			, m_Anchor(luaL_ref(stoppedThread, LUA_REGISTRYINDEX))
		{
			lua_sethook(Lua, &OnEvaluation, LUA_MASKCOUNT, EvaluationHookPeriod);
		}

		~Inspection()
		{
			for (const int reference : m_References)
				luaL_unref(Lua, LUA_REGISTRYINDEX, reference);
			luaL_unref(Lua, LUA_REGISTRYINDEX, m_Anchor);
		}

		Inspection(const Inspection&) = delete;
		Inspection& operator=(const Inspection&) = delete;

		// Calls the function below its arguments, as evaluated code: outside the stopped call's budget, with one of its own.
		int Call(int arguments, int results)
		{
			const ScriptCallBudget::Exemption exemption(Owner.Context->Budget);
			int budget = MaxEvaluationInstructions;
			int* const previous = std::exchange(s_EvaluationBudget, &budget);
			lua_sethook(Lua, &OnEvaluation, LUA_MASKCOUNT, EvaluationHookPeriod);
			// The stopped thread is inside a hook, but may run code again: handlers of an event that the expression emits.
			const bool hooks = SetHooksAllowed(StoppedThread, true);
			const int status = lua_pcall(Lua, arguments, results, 0);
			SetHooksAllowed(StoppedThread, hooks);
			s_EvaluationBudget = previous;
			return status;
		}

		// The value on top (popped) as the registry keeps it until the script goes on.
		int Keep()
		{
			m_References.push_back(luaL_ref(Lua, LUA_REGISTRYINDEX));
			return m_References.back();
		}

		std::string Describe(int index)
		{
			index = lua_absindex(Lua, index);
			switch (lua_type(Lua, index))
			{
				case LUA_TSTRING:
				{
					size_t length = 0;
					const char* text = lua_tolstring(Lua, index, &length);
					return Quote({ text, length });
				}
				case LUA_TTABLE:
				{
					const auto length = static_cast<uint64_t>(lua_rawlen(Lua, index));
					lua_pushnil(Lua);
					const bool empty = lua_next(Lua, index) == 0;
					if (!empty)
						lua_pop(Lua, 2);
					return empty ? "{}" : length > 0 ? fmt::format("{{...}} (#{})", length)
													 : "{...}";
				}
				case LUA_TFUNCTION:
				{
					lua_Debug info{};
					lua_pushvalue(Lua, index);
					lua_getinfo(Lua, ">S", &info);
					return info.what[0] == 'C' ? "function [C]" : fmt::format("function {}:{}", info.short_src, info.linedefined);
				}
				case LUA_TTHREAD:
					return "coroutine";
				case LUA_TLIGHTUSERDATA:
					return "userdata";
				default:
					break;
			}
			// Numbers as Lua writes them, and the engine's types as print does.
			lua_pushcfunction(Lua, &ConvertToText);
			lua_pushvalue(Lua, index);
			const int status = Call(1, 1);
			size_t length = 0;
			const char* text = lua_tolstring(Lua, -1, &length);
			std::string result = text ? std::string(text, length) : "?";
			lua_pop(Lua, 1);
			if (status != LUA_OK)
				return "(its __tostring failed)";
			// An entity's name is a player's or a file's text.
			const bool plain = result.size() <= MaxStringLength && [&]() {
				for (size_t i = 0; i < result.size();)
				{
					const size_t sequence = TextEncoding::Utf8SequenceLength(result, i);
					if (sequence == 0)
						return false;
					i += sequence;
				}
				return true;
			}();
			return plain ? result : Quote(result);
		}

		const State Owner;
		lua_State* const StoppedThread;
		const int StoppedLevel;
		lua_State* const Lua;

	private:
		int m_Anchor;
		std::vector<int> m_References;
	};

	bool ScriptDebugger::HitRule::Matches(uint64_t hits) const
	{
		switch (Compare)
		{
			case Comparison::Always:
				return true;
			case Comparison::Equal:
				return hits == Count;
			case Comparison::Greater:
				return hits > Count;
			case Comparison::GreaterEqual:
				return hits >= Count;
			case Comparison::Less:
				return hits < Count;
			case Comparison::LessEqual:
				return hits <= Count;
			case Comparison::Every:
				return hits % Count == 0;
		}
		return true;
	}

	std::optional<ScriptDebugger::HitRule> ScriptDebugger::ParseHitCondition(std::string_view text)
	{
		text = Trim(text);
		if (text.empty())
			return HitRule{};
		using enum HitRule::Comparison;
		// Longer operators first.
		constexpr std::pair<std::string_view, HitRule::Comparison> Operators[] = { { ">=", GreaterEqual }, { "<=", LessEqual }, { "==", Equal }, { ">", Greater }, { "<", Less }, { "%", Every } };
		HitRule rule{ .Compare = Equal };
		for (const auto& [token, comparison] : Operators)
		{
			if (!text.starts_with(token))
				continue;
			rule.Compare = comparison;
			text = Trim(text.substr(token.size()));
			break;
		}
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), rule.Count);
		if (error != std::errc() || end != text.data() + text.size() || (rule.Compare == Every && rule.Count == 0))
			return std::nullopt;
		return rule;
	}

	ScriptDebugger::ScriptDebugger() = default;

	ScriptDebugger::~ScriptDebugger()
	{
		Detach();
	}

	bool ScriptDebugger::Attach(Listener& listener)
	{
		if (s_Attached)
			return false;
		s_Attached = this;
		m_Listener = &listener;
		m_PauseRequested = false;
		m_StopOnErrors = false;
		for (const State& state : s_States)
			ApplyHooks(state, true);
		return true;
	}

	void ScriptDebugger::Detach()
	{
		if (!IsAttached())
			return;
		EndStep();
		s_Attached = nullptr;
		m_Listener = nullptr;
		m_Breakpoints.clear();
		m_BreakpointLines.clear();
		for (const State& state : s_States)
			ApplyHooks(state, false);
		m_Stopped = false;
	}

	void ScriptDebugger::ApplyHooks(const State& state, bool debugged)
	{
		ScriptCallBudget& budget = state.Context->Budget;
		budget.SetDebugged(debugged);
		ForEachLuaThread(state.Main, [&](lua_State* thread) { budget.ApplyHook(thread); });
	}

	void ScriptDebugger::AddState(lua_State* state, ScriptContext& context)
	{
		s_States.push_back({ .Main = state, .Context = &context });
		if (s_Attached)
			ApplyHooks(s_States.back(), true);
	}

	void ScriptDebugger::RemoveState(ScriptContext& context)
	{
		if (s_Attached && s_Attached->m_Step.Owner.Context == &context)
			s_Attached->EndStep();
		context.Budget.SetDebugged(false);
		std::erase_if(s_States, [&](const State& state) { return state.Context == &context; });
	}

	const ScriptDebugger::State* ScriptDebugger::FindState(lua_State* thread)
	{
		const ScriptCallBudget& budget = ScriptCallBudget::Get(thread);
		const auto it = std::ranges::find_if(s_States, [&](const State& state) { return &state.Context->Budget == &budget; });
		return it != s_States.end() ? &*it : nullptr;
	}

	std::vector<int> ScriptDebugger::GetBreakableLines(const std::string& script, std::string& outError)
	{
		const std::filesystem::path path = Project::ResolvePath(script);
		std::string error = "it is outside the project";
		std::optional<std::string> source;
		if (Project::IsInside(path))
			source = FileSystem::ReadTextFile(path, &error);
		if (!source)
		{
			outError = "cannot read '" + script + "' (" + error + ")";
			return {};
		}
		lua_State* state = luaL_newstate();
		if (!state)
		{
			outError = "out of memory";
			return {};
		}
		std::vector<int> lines;
		if (luaL_loadbufferx(state, source->data(), source->size(), ("@" + script).c_str(), "t") == LUA_OK)
		{
			const std::set<int> found = CollectLuaLines(state);
			lines.assign(found.begin(), found.end());
		}
		else
		{
			outError = lua_tostring(state, -1);
		}
		lua_close(state);
		return lines;
	}

	std::vector<ScriptBreakpointStatus> ScriptDebugger::SetBreakpoints(const std::string& script, const std::vector<ScriptBreakpoint>& breakpoints)
	{
		std::map<int, Breakpoint> previous;
		if (const auto it = m_Breakpoints.find(script); it != m_Breakpoints.end())
		{
			previous = std::move(it->second);
			m_Breakpoints.erase(it);
		}

		std::vector<ScriptBreakpointStatus> result;
		std::map<int, Breakpoint> placed;
		std::string error;
		const std::vector<int> lines = breakpoints.empty() ? std::vector<int>() : GetBreakableLines(script, error);
		for (const ScriptBreakpoint& wanted : breakpoints)
		{
			ScriptBreakpointStatus& status = result.emplace_back(ScriptBreakpointStatus{ .Line = wanted.Line });
			const auto line = std::ranges::lower_bound(lines, wanted.Line);
			const std::optional<HitRule> hits = ParseHitCondition(wanted.HitCondition);
			if (!error.empty())
				status.Message = error;
			else if (line == lines.end())
				status.Message = "there is no code at or after this line";
			else if (!hits)
				status.Message = "the hit condition must be a number, optionally after >, >=, <, <=, == or % (every nth hit)";
			if (!hits || !status.Message.empty())
			{
				status.Id = m_NextBreakpointId++;
				continue;
			}
			Breakpoint breakpoint{ .Settings = wanted, .Hits = *hits };
			breakpoint.Settings.Line = *line;
			// Clients send all of a file's again when one changes, which must not start the others' hits over.
			const auto same = previous.find(*line);
			if (same != previous.end() && same->second.Settings.Condition == wanted.Condition && same->second.Settings.HitCondition == wanted.HitCondition && same->second.Settings.LogMessage == wanted.LogMessage)
			{
				breakpoint.Id = same->second.Id;
				breakpoint.HitCount = same->second.HitCount;
			}
			else
			{
				breakpoint.Id = m_NextBreakpointId++;
			}
			const auto it = placed.try_emplace(*line, std::move(breakpoint)).first;
			status.Id = it->second.Id;
			status.Verified = true;
			status.Line = *line;
		}
		if (!placed.empty())
			m_Breakpoints.emplace(script, std::move(placed));

		m_BreakpointLines.clear();
		for (const auto& [file, entries] : m_Breakpoints)
		{
			const auto last = static_cast<size_t>(entries.rbegin()->first);
			if (last >= m_BreakpointLines.size())
				m_BreakpointLines.resize(last + 1);
			for (const auto& [line, breakpoint] : entries)
				m_BreakpointLines[static_cast<size_t>(line)] = true;
		}
		return result;
	}

	// Holds no C++ object: raising longjmps out of it.
	bool ScriptDebugger::ChargeEvaluation(lua_State* thread, int instructions)
	{
		if (!s_EvaluationBudget)
			return false;
		*s_EvaluationBudget -= instructions;
		if (*s_EvaluationBudget > 0)
			return true;
		// As the instruction limit does: a pcall in the code cannot outlast it.
		lua_sethook(thread, lua_gethook(thread), lua_gethookmask(thread) | LUA_MASKCOUNT, 1);
		// Level 0: a hook has no frame of its own, so that is the running function.
		luaL_where(thread, 0);
		lua_pushfstring(thread, "stopped after %d instructions (an endless loop?)", MaxEvaluationInstructions);
		lua_concat(thread, 2);
		lua_error(thread);
		return true;
	}

	void ScriptDebugger::OnLine(lua_State* thread, int line)
	{
		// Code that a stop's evaluation runs stops nowhere.
		if (!s_Attached || s_Attached->IsStopped() || s_EvaluationBudget)
			return;
		if (const State* state = FindState(thread))
			s_Attached->HandleLine(*state, thread, line);
	}

	void ScriptDebugger::OnError(lua_State* thread, int level, const char* message) noexcept
	{
		if (!s_Attached || !s_Attached->m_StopOnErrors || s_Attached->IsStopped() || s_EvaluationBudget)
			return;
		if (const State* state = FindState(thread))
			s_Attached->Stop(*state, thread, level, { .Reason = ScriptStopReason::Error, .Text = std::string(ScriptErrorText::Split(message).Message) });
	}

	void ScriptDebugger::HandleLine(const State& state, lua_State* thread, int line)
	{
		if (m_Interrupted.load(std::memory_order_relaxed) && m_Interrupted.exchange(false))
		{
			m_Listener->OnInterrupted();
			if (!IsAttached())
				return;
		}
		const bool stepped = IsStepDone(thread);
		const bool marked = line >= 0 && static_cast<size_t>(line) < m_BreakpointLines.size() && m_BreakpointLines[static_cast<size_t>(line)];
		if (!stepped && !marked && !m_PauseRequested)
			return;

		lua_Debug info{};
		if (!lua_getstack(thread, 0, &info) || !lua_getinfo(thread, "S", &info))
			return;
		const bool inFile = info.source[0] == '@';
		if (marked && inFile)
		{
			const std::string script(info.source + 1);
			if (const auto file = m_Breakpoints.find(script); file != m_Breakpoints.end())
			{
				if (const auto entry = file->second.find(line); entry != file->second.end())
				{
					std::string text;
					// Read before: conditions run code.
					const int id = entry->second.Id;
					const bool evaluates = !entry->second.Settings.Condition.empty() || !entry->second.Settings.LogMessage.empty();
					if (evaluates)
						BeginInspection(state, thread, 0);
					const bool stop = Hit(entry->second, script, line, text);
					if (evaluates)
						EndInspection();
					if (stop)
					{
						Stop(state, thread, 0, { .Reason = ScriptStopReason::Breakpoint, .Text = std::move(text), .BreakpointId = id });
						return;
					}
				}
			}
		}
		if (m_PauseRequested)
			Stop(state, thread, 0, { .Reason = ScriptStopReason::Pause });
		else if (stepped && inFile)
			Stop(state, thread, 0, { .Reason = ScriptStopReason::Step });
	}

	bool ScriptDebugger::Hit(Breakpoint& breakpoint, const std::string& script, int line, std::string& outText)
	{
		// Copied: what the expressions run may lead back here through the listener's output.
		const ScriptBreakpoint settings = breakpoint.Settings;
		if (!settings.Condition.empty())
		{
			std::string error;
			const bool evaluated = EvaluateToTop(1, settings.Condition, error);
			const bool holds = evaluated && lua_toboolean(m_Inspection->Lua, -1);
			if (evaluated)
				lua_pop(m_Inspection->Lua, 1);
			else
				outText = "the condition '" + settings.Condition + "' failed: " + error;
			// A condition that cannot be told stops, or a typing error would look like code that never runs.
			if (!evaluated)
				return true;
			if (!holds)
				return false;
		}
		if (!breakpoint.Hits.Matches(++breakpoint.HitCount))
			return false;
		if (settings.LogMessage.empty())
			return true;

		std::string text;
		std::string_view rest = settings.LogMessage;
		while (!rest.empty())
		{
			const size_t open = rest.find('{');
			const size_t close = open == std::string_view::npos ? open : rest.find('}', open);
			if (close == std::string_view::npos)
				break;
			text += rest.substr(0, open);
			std::string error;
			const std::optional<ScriptVariable> value = Evaluate(1, std::string(rest.substr(open + 1, close - open - 1)), error);
			text += value ? value->Value : "<" + error + ">";
			rest.remove_prefix(close + 1);
		}
		text += rest;
		m_Listener->OnOutput(text, script, line);
		return false;
	}

	void ScriptDebugger::Stop(const State& state, lua_State* thread, int level, const ScriptStop& stop)
	{
		// The caller's lives in a list that evaluated code may change.
		const State owner = state;
		const auto start = std::chrono::steady_clock::now();
		m_PauseRequested = false;
		EndStep();
		BeginInspection(owner, thread, level);
		m_Stopped = true;
		m_Listener->WaitWhileStopped(stop);
		SV_CORE_ASSERT(!m_Stopped, "the listener returns once the script may go on");
		m_Stopped = false;
		EndInspection();
		// Coroutines that expressions made have the hook of evaluated code.
		if (IsAttached())
			ApplyHooks(owner, true);
		owner.Context->Profiler.Exclude(std::chrono::steady_clock::now() - start);
	}

	void ScriptDebugger::BeginInspection(const State& state, lua_State* thread, int level)
	{
		lua_checkstack(thread, LUA_MINSTACK);
		m_Inspection = CreateScope<Inspection>(state, thread, level);
		CollectFrames(thread, level);
	}

	void ScriptDebugger::EndInspection()
	{
		m_Inspection.reset();
		m_Frames.clear();
		m_FrameInfos.clear();
		m_Containers.clear();
	}

	void ScriptDebugger::CollectFrames(lua_State* thread, int level)
	{
		const auto collect = [&](lua_State* from, int first) {
			lua_Debug info{};
			for (int i = first; m_Frames.size() < MaxFrames && lua_getstack(from, i, &info); i++)
			{
				lua_getinfo(from, "Snl", &info);
				ScriptStackFrame frame{ .Id = static_cast<int>(m_Frames.size()) + 1 };
				if (info.what[0] == 'C')
					frame.Name = fmt::format("{} [C]", info.name ? info.name : "?");
				else if (info.what[0] == 'm')
					frame.Name = "main chunk";
				else
					frame.Name = info.name ? info.name : fmt::format("function <{}:{}>", info.short_src, info.linedefined);
				if (info.source[0] == '@' && info.currentline > 0)
					frame.Script = info.source + 1;
				frame.Line = std::max(info.currentline, 0);
				m_Frames.push_back({ .Thread = from, .Level = i });
				m_FrameInfos.push_back(std::move(frame));
			}
		};
		collect(thread, level);
		lua_State* const main = m_Inspection->Owner.Main;
		if (lua_Debug info; thread == main || !lua_getstack(main, 0, &info) || m_Frames.size() >= MaxFrames)
			return;
		m_Frames.push_back({});
		m_FrameInfos.push_back({ .Id = static_cast<int>(m_Frames.size()), .Name = "(the coroutine was resumed from)" });
		collect(main, 0);
	}

	const ScriptDebugger::Frame* ScriptDebugger::FindFrame(int id) const
	{
		return id > 0 && static_cast<size_t>(id) <= m_Frames.size() && m_Frames[static_cast<size_t>(id) - 1].Thread ? &m_Frames[static_cast<size_t>(id) - 1] : nullptr;
	}

	int ScriptDebugger::AddContainer(Container container)
	{
		m_Containers.push_back(std::move(container));
		return static_cast<int>(m_Containers.size());
	}

	void ScriptDebugger::Continue()
	{
		m_Stopped = false;
	}

	void ScriptDebugger::StepOn(Step step)
	{
		if (!m_Stopped || !m_Inspection)
			return;
		lua_State* const thread = m_Inspection->StoppedThread;
		m_Step.Kind = step;
		m_Step.Owner = m_Inspection->Owner;
		m_Step.Thread = thread;
		m_Step.Depth = GetDepth(thread) - m_Inspection->StoppedLevel;
		lua_pushthread(thread);
		m_Step.Anchor = luaL_ref(thread, LUA_REGISTRYINDEX);
		m_Stopped = false;
	}

	void ScriptDebugger::EndStep()
	{
		if (m_Step.Kind)
			luaL_unref(m_Step.Thread, LUA_REGISTRYINDEX, m_Step.Anchor);
		m_Step = {};
	}

	bool ScriptDebugger::IsStepDone(lua_State* thread) const
	{
		if (!m_Step.Kind)
			return false;
		if (*m_Step.Kind == Step::Into)
			return true;
		if (thread != m_Step.Thread)
			return false;
		const int depth = GetDepth(thread);
		return *m_Step.Kind == Step::Over ? depth <= m_Step.Depth : depth < m_Step.Depth;
	}

	void ScriptDebugger::OnCallEnded(const ScriptCallBudget& budget)
	{
		if (!s_Attached || !s_Attached->m_Step.Kind || *s_Attached->m_Step.Kind == Step::Into || &s_Attached->m_Step.Owner.Context->Budget != &budget)
			return;
		const StepState& step = s_Attached->m_Step;
		if (step.Thread == step.Owner.Main || lua_status(step.Thread) != LUA_YIELD)
			s_Attached->EndStep();
	}

	std::vector<ScriptScope> ScriptDebugger::GetScopes(int frame)
	{
		std::vector<ScriptScope> scopes;
		const Frame* const found = m_Inspection ? FindFrame(frame) : nullptr;
		if (!found)
			return scopes;
		scopes.push_back({ .Name = "Locals", .Reference = AddContainer({ .Type = Container::Kind::Locals, .Frame = frame }) });
		scopes.push_back({ .Name = "Upvalues", .Reference = AddContainer({ .Type = Container::Kind::Upvalues, .Frame = frame }) });
		lua_pushglobaltable(m_Inspection->Lua);
		scopes.push_back({ .Name = "Globals", .Reference = AddContainer({ .Type = Container::Kind::Table, .Frame = frame, .Registry = m_Inspection->Keep(), .Expression = "_G" }) });
		return scopes;
	}

	ScriptVariable ScriptDebugger::TakeVariable(std::string name, std::string expression, int frame)
	{
		lua_State* const lua = m_Inspection->Lua;
		ScriptVariable variable{ .Name = std::move(name), .Value = m_Inspection->Describe(-1), .Type = luaL_typename(lua, -1), .Expression = std::move(expression) };
		if (lua_type(lua, -1) == LUA_TTABLE)
			variable.Reference = AddContainer({ .Type = Container::Kind::Table, .Frame = frame, .Registry = m_Inspection->Keep(), .Expression = variable.Expression });
		else
			lua_pop(lua, 1);
		return variable;
	}

	std::string ScriptDebugger::DescribeKey()
	{
		lua_State* const lua = m_Inspection->Lua;
		if (lua_type(lua, -1) == LUA_TSTRING)
		{
			size_t length = 0;
			const char* text = lua_tolstring(lua, -1, &length);
			if (IsIdentifier({ text, length }))
				return std::string(text, length);
		}
		return "[" + m_Inspection->Describe(-1) + "]";
	}

	std::optional<std::vector<ScriptVariable>> ScriptDebugger::GetVariables(int reference)
	{
		if (!m_Inspection || reference <= 0 || static_cast<size_t>(reference) > m_Containers.size())
			return std::nullopt;
		// Copied: listing adds containers.
		const Container container = m_Containers[static_cast<size_t>(reference) - 1];
		lua_State* const lua = m_Inspection->Lua;
		std::vector<ScriptVariable> variables;
		const auto isFull = [&](size_t left) {
			if (variables.size() < MaxVariables)
				return false;
			variables.push_back({ .Name = "...", .Value = fmt::format("{} more", left) });
			return true;
		};

		if (container.Type == Container::Kind::Table)
		{
			lua_rawgeti(lua, LUA_REGISTRYINDEX, container.Registry);
			const int table = lua_gettop(lua);
			// The keys, so that they can be sorted: a table has no order that would help a reader.
			lua_newtable(lua);
			struct Entry
			{
				int Class = 0;
				double Number = 0.0;
				std::string Name;
				lua_Integer Key = 0;
			};
			std::vector<Entry> entries;
			for (lua_pushnil(lua); lua_next(lua, table) != 0;)
			{
				lua_pop(lua, 1);
				const bool number = lua_type(lua, -1) == LUA_TNUMBER;
				entries.push_back({ .Class = number ? 0 : lua_type(lua, -1) == LUA_TSTRING ? 1
																						   : 2,
									.Number = number ? lua_tonumber(lua, -1) : 0.0,
									.Name = DescribeKey(),
									.Key = static_cast<lua_Integer>(entries.size()) + 1 });
				lua_pushvalue(lua, -1);
				lua_rawseti(lua, table + 1, entries.back().Key);
			}
			std::ranges::sort(entries, [](const Entry& a, const Entry& b) { return std::tie(a.Class, a.Number, a.Name, a.Key) < std::tie(b.Class, b.Number, b.Name, b.Key); });
			for (const Entry& entry : entries)
			{
				if (isFull(entries.size() - variables.size()))
					break;
				lua_rawgeti(lua, table + 1, entry.Key);
				lua_rawget(lua, table);
				std::string expression;
				if (!container.Expression.empty() && entry.Class < 2)
					expression = container.Expression + (entry.Name.front() == '[' ? "" : ".") + entry.Name;
				variables.push_back(TakeVariable(entry.Name, std::move(expression), container.Frame));
			}
			if (lua_getmetatable(lua, table))
				variables.push_back(TakeVariable(MetatableName, {}, container.Frame));
			lua_settop(lua, table - 1);
			return variables;
		}

		const Frame* const frame = FindFrame(container.Frame);
		lua_Debug info{};
		if (!frame || !lua_checkstack(frame->Thread, 2) || !lua_getstack(frame->Thread, frame->Level, &info))
			return std::nullopt;
		if (container.Type == Container::Kind::Upvalues)
		{
			lua_getinfo(frame->Thread, "f", &info);
			lua_xmove(frame->Thread, lua, 1);
			for (int i = 1; const char* name = lua_getupvalue(lua, -1, i); i++)
			{
				// Every function that uses a global has _ENV, which is the Globals scope.
				if (IsVariable(name) && std::strcmp(name, "_ENV") != 0)
					variables.push_back(TakeVariable(name, name, container.Frame));
				else
					lua_pop(lua, 1);
			}
			lua_pop(lua, 1);
			return variables;
		}
		for (int i = 1; const char* name = lua_getlocal(frame->Thread, &info, i); i++)
		{
			lua_xmove(frame->Thread, lua, 1);
			if (!IsVariable(name))
			{
				lua_pop(lua, 1);
				continue;
			}
			// A later local of the same name hides an earlier one, from expressions too.
			std::erase_if(variables, [&](const ScriptVariable& variable) { return variable.Name == name; });
			variables.push_back(TakeVariable(name, name, container.Frame));
		}
		for (int i = 1; lua_getlocal(frame->Thread, &info, -i); i++)
		{
			lua_xmove(frame->Thread, lua, 1);
			variables.push_back(TakeVariable(fmt::format("...[{}]", i), {}, container.Frame));
			if (isFull(0))
				break;
		}
		return variables;
	}

	bool ScriptDebugger::EvaluateToTop(int frameId, const std::string& code, std::string& outError)
	{
		if (!m_Inspection)
		{
			outError = "no script is stopped";
			return false;
		}
		const Frame* const frame = FindFrame(frameId);
		if (frameId != 0 && !frame)
		{
			outError = "no such frame";
			return false;
		}
		if (frame && !lua_checkstack(frame->Thread, 2))
		{
			outError = "the script has no stack left";
			return false;
		}
		lua_State* const lua = m_Inspection->Lua;
		const int base = lua_gettop(lua);
		const auto fail = [&]() {
			outError = ScriptErrorText::PopAsText(lua);
			lua_settop(lua, base);
			return false;
		};
		// An expression first, as the console does; when it is neither, the statement's error says more.
		const std::string expression = "return " + code;
		if (luaL_loadbufferx(lua, expression.data(), expression.size(), ConsoleChunk, "t") != LUA_OK)
		{
			lua_pop(lua, 1);
			if (luaL_loadbufferx(lua, code.data(), code.size(), ConsoleChunk, "t") != LUA_OK)
				return fail();
		}
		const int chunk = lua_gettop(lua);

		// Outlives the call; a function the code leaves behind keeps the environment, which then reads the globals.
		void* const memory = lua_newuserdatauv(lua, sizeof(EvaluationScope), 0);
		auto* const scope = new (memory) EvaluationScope{ .Thread = frame ? frame->Thread : nullptr, .Level = frame ? frame->Level : 0 };
		const int scopeIndex = lua_gettop(lua);
		lua_pushglobaltable(lua);
		if (lua_Debug info{}; frame && lua_getstack(frame->Thread, frame->Level, &info))
		{
			// A chunk loaded with an environment of its own has that for globals.
			if (const int upvalue = PushFunctionAndFindUpvalue(lua, frame->Thread, info, "_ENV"); upvalue != 0)
			{
				lua_getupvalue(lua, -1, upvalue);
				lua_replace(lua, scopeIndex + 1);
			}
			lua_pop(lua, 1);
		}
		lua_newtable(lua);
		lua_newtable(lua);
		for (const auto& [event, function] : { std::pair{ "__index", &ReadScopeVariable }, std::pair{ "__newindex", &WriteScopeVariable } })
		{
			lua_pushvalue(lua, scopeIndex);
			lua_pushvalue(lua, scopeIndex + 1);
			lua_pushcclosure(lua, function, 2);
			lua_setfield(lua, -2, event);
		}
		lua_setmetatable(lua, -2);
		lua_setupvalue(lua, chunk, 1);
		lua_pushvalue(lua, chunk);
		const int status = m_Inspection->Call(0, 1);
		scope->Thread = nullptr;
		if (status != LUA_OK)
			return fail();
		lua_replace(lua, chunk);
		lua_settop(lua, chunk);
		return true;
	}

	std::optional<ScriptVariable> ScriptDebugger::Evaluate(int frame, const std::string& code, std::string& outError)
	{
		if (!EvaluateToTop(frame, code, outError))
			return std::nullopt;
		const std::string_view text = Trim(code);
		// What can be looked into again: names and fields, not calls, which would run each time.
		const bool path = !text.empty() && std::ranges::all_of(text, [](char c) { return IsIdentifier(std::string_view(&c, 1)) || (c >= '0' && c <= '9') || c == '.'; });
		return TakeVariable(std::string(text), path ? std::string(text) : std::string(), std::max(frame, 1));
	}

	std::optional<ScriptVariable> ScriptDebugger::SetVariable(int reference, const std::string& name, const std::string& expression, std::string& outError)
	{
		if (!m_Inspection || reference <= 0 || static_cast<size_t>(reference) > m_Containers.size())
		{
			outError = "no such variable";
			return std::nullopt;
		}
		const Container container = m_Containers[static_cast<size_t>(reference) - 1];
		if (!EvaluateToTop(container.Frame, expression, outError))
			return std::nullopt;
		lua_State* const lua = m_Inspection->Lua;
		const int value = lua_gettop(lua);
		bool found = false;
		if (container.Type == Container::Kind::Table)
		{
			lua_rawgeti(lua, LUA_REGISTRYINDEX, container.Registry);
			for (lua_pushnil(lua); lua_next(lua, value + 1) != 0;)
			{
				lua_pop(lua, 1);
				if (DescribeKey() != name)
					continue;
				// Raw, as it is shown: no metamethod sees a debugger's change.
				lua_pushvalue(lua, value);
				lua_rawset(lua, value + 1);
				found = true;
				break;
			}
		}
		else if (const Frame* const frame = FindFrame(container.Frame))
		{
			lua_Debug info{};
			if (lua_getstack(frame->Thread, frame->Level, &info))
			{
				if (container.Type == Container::Kind::Upvalues)
				{
					if (const int upvalue = PushFunctionAndFindUpvalue(lua, frame->Thread, info, name.c_str()); upvalue != 0)
					{
						lua_pushvalue(lua, value);
						found = lua_setupvalue(lua, -2, upvalue) != nullptr;
					}
				}
				else if (const int local = FindLocal(frame->Thread, info, name.c_str()); local != 0)
				{
					lua_pushvalue(lua, value);
					lua_xmove(lua, frame->Thread, 1);
					found = lua_setlocal(frame->Thread, &info, local) != nullptr;
				}
			}
		}
		lua_settop(lua, value);
		if (!found)
		{
			lua_pop(lua, 1);
			outError = "'" + name + "' cannot be set";
			return std::nullopt;
		}
		return TakeVariable(name, {}, container.Frame);
	}

}
