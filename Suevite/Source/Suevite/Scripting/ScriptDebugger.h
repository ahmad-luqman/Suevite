#pragma once

#include "Suevite/Core/Base.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace Suevite {

	class ScriptCallBudget;
	class ScriptContext;

	struct ScriptBreakpoint
	{
		int Line = 0;
		// A Lua expression in the frame's scope: the script stops only where it is true. Empty: always.
		std::string Condition;
		// Which hits count: "5", or a comparison ("> 5", ">= 5", "< 5", "<= 5", "== 5"), or "% 5" for every fifth. Empty: all.
		std::string HitCondition;
		// Reported instead of stopping, with each {expression} replaced by its value. Empty: stop.
		std::string LogMessage;
	};

	struct ScriptBreakpointStatus
	{
		int Id = 0;
		bool Verified = false;
		// Where it is: the next line with code, when the line asked for has none.
		int Line = 0;
		// Why it is not verified.
		std::string Message;
	};

	struct ScriptStackFrame
	{
		int Id = 0;
		std::string Name;
		// The script's project path; empty for C functions and code that is in no file (the console's).
		std::string Script;
		int Line = 0;
	};

	struct ScriptVariable
	{
		std::string Name;
		std::string Value;
		std::string Type;
		// What GetVariables takes to look inside; 0 when there is nothing to see.
		int Reference = 0;
		// An expression for Evaluate, or empty.
		std::string Expression;
	};

	struct ScriptScope
	{
		std::string Name;
		int Reference = 0;
	};

	enum class ScriptStopReason : uint8_t
	{
		Breakpoint,
		Step,
		Pause,
		Error
	};

	struct ScriptStop
	{
		ScriptStopReason Reason = ScriptStopReason::Pause;
		// The error, or what is wrong with the breakpoint's condition.
		std::string Text;
		int BreakpointId = 0;
	};

	// Stops scripts at breakpoints, steps through them and shows their variables, for whoever attaches (DebugAdapter). It works on
	// every playing scene of the process, those of in-process network clients included. Main thread only, except Interrupt and
	// IsStopped.
	//
	// A stop blocks: the script is somewhere below a scene update, and Lua cannot leave it there, so the listener's WaitWhileStopped
	// runs, serving requests, until one of them resumes the script. Everything else on the main thread waits with it.
	//
	// Scripts run at full speed while nobody is attached. Attached, a line hook slows tight Lua several times over
	// (ScriptCallBudget owns the hook, since Lua has one per thread).
	class ScriptDebugger
	{
	public:
		class Listener
		{
		public:
			// Returns once the script may go on: when IsStopped is false.
			virtual void WaitWhileStopped(const ScriptStop& stop) = 0;
			// After Interrupt, from inside a running script: may set breakpoints, pause and detach.
			virtual void OnInterrupted() = 0;
			// A log point's text, or a problem with a breakpoint's expressions.
			virtual void OnOutput(const std::string& text, const std::string& script, int line) = 0;

		protected:
			~Listener() = default;
		};

		ScriptDebugger();
		~ScriptDebugger();

		ScriptDebugger(const ScriptDebugger&) = delete;
		ScriptDebugger& operator=(const ScriptDebugger&) = delete;

		// One debugger is attached at a time; false when another is.
		bool Attach(Listener& listener);
		// Forgets the breakpoints and lets a stopped script go on.
		void Detach();
		bool IsAttached() const { return s_Attached == this; }

		// Replaces the breakpoints of one script (a project path). The result has one entry for each, in order.
		std::vector<ScriptBreakpointStatus> SetBreakpoints(const std::string& script, const std::vector<ScriptBreakpoint>& breakpoints);
		// Lines of the script with code to stop at, in order; empty with the reason when it does not compile.
		static std::vector<int> GetBreakableLines(const std::string& script, std::string& outError);
		// Stop where a script error is raised that no pcall in the script catches.
		void SetStopOnErrors(bool stop) { m_StopOnErrors = stop; }

		// Stops at the next line any script runs.
		void Pause() { m_PauseRequested = true; }
		// Any thread: makes a running script call OnInterrupted soon, even one in an endless loop.
		void Interrupt() { m_Interrupted.store(true, std::memory_order_relaxed); }

		// Any thread.
		bool IsStopped() const { return m_Stopped.load(std::memory_order_relaxed); }

		// The rest works only while stopped.

		void Continue();
		// Goes on to the next line: Into, of anything that runs; Over, of this function or, when it returns, its callers; Out, of
		// its callers. Over and Out end where the engine's call into Lua does: the script then runs on. In a coroutine that waits,
		// they stop when it goes on.
		enum class Step : uint8_t
		{
			Into,
			Over,
			Out
		};
		void StepOn(Step step);

		// Innermost first. A coroutine's are followed by those of the code that resumed it, if a script did.
		const std::vector<ScriptStackFrame>& GetFrames() const { return m_FrameInfos; }
		std::vector<ScriptScope> GetScopes(int frame);
		// At most MaxVariables. No metamethods run, except the __tostring of the engine's types.
		std::optional<std::vector<ScriptVariable>> GetVariables(int reference);
		// Runs code in the scope of a frame (0: with globals only): an expression, or statements. It may change anything the script
		// itself could, and is stopped after MaxEvaluationInstructions. nullopt with the error.
		std::optional<ScriptVariable> Evaluate(int frame, const std::string& code, std::string& outError);
		// Sets a variable GetVariables(reference) listed to the value of an expression.
		std::optional<ScriptVariable> SetVariable(int reference, const std::string& name, const std::string& expression, std::string& outError);

		static constexpr size_t MaxVariables = 1000;
		static constexpr size_t MaxFrames = 200;
		static constexpr size_t MaxStringLength = 1024;
		static constexpr int MaxEvaluationInstructions = 10'000'000;

		// For the scripting module. A playing scene's Lua state; its host's coroutines are debugged too.
		static void AddState(lua_State* state, ScriptContext& context);
		static void RemoveState(ScriptContext& context);
		// From the hook, never inlined into it: the hook leaves by longjmp, and these hold C++ objects.
		// From the hook of any thread: true while evaluated code runs, which pays for the instructions (raising an error when it
		// has none left) instead of the script's call. A thread without a count hook pays one per line.
		SV_NOINLINE static bool ChargeEvaluation(lua_State* thread, int instructions);
		SV_NOINLINE static void OnLine(lua_State* thread, int line);
		// Before an uncaught error unwinds. `level`: the first of the thread's frames that belongs to the script.
		SV_NOINLINE static void OnError(lua_State* thread, int level, const char* message) noexcept;
		// The outermost call into the state's Lua returned.
		static void OnCallEnded(const ScriptCallBudget& budget);

	private:
		struct State
		{
			lua_State* Main = nullptr;
			ScriptContext* Context = nullptr;
		};
		struct Frame
		{
			lua_State* Thread = nullptr;
			int Level = 0;
		};
		struct HitRule
		{
			enum class Comparison : uint8_t
			{
				Always,
				Equal,
				Greater,
				GreaterEqual,
				Less,
				LessEqual,
				Every
			};
			Comparison Compare = Comparison::Always;
			uint64_t Count = 0;
			bool Matches(uint64_t hits) const;
		};
		struct Breakpoint
		{
			int Id = 0;
			ScriptBreakpoint Settings;
			HitRule Hits;
			uint64_t HitCount = 0;
		};
		// What a variable reference names.
		struct Container
		{
			enum class Kind : uint8_t
			{
				Locals,
				Upvalues,
				Table
			};
			Kind Type = Kind::Table;
			int Frame = 0;
			// Table: where the registry keeps it.
			int Registry = 0;
			std::string Expression;
		};
		struct StepState
		{
			std::optional<Step> Kind;
			State Owner;
			lua_State* Thread = nullptr;
			// Keeps the thread alive, so it can be asked whether it still waits.
			int Anchor = 0;
			int Depth = 0;
		};
		// The Lua side of an inspection, on a thread of its own: the script's may be out of stack, and hooks are off in it.
		class Inspection;

		static const State* FindState(lua_State* thread);
		static std::optional<HitRule> ParseHitCondition(std::string_view text);
		static void ApplyHooks(const State& state, bool debugged);

		void HandleLine(const State& state, lua_State* thread, int line);
		bool IsStepDone(lua_State* thread) const;
		void EndStep();
		// Whether the breakpoint asks for a stop; outText says when that is because its condition failed.
		bool Hit(Breakpoint& breakpoint, const std::string& script, int line, std::string& outText);
		void Stop(const State& state, lua_State* thread, int level, const ScriptStop& stop);
		void BeginInspection(const State& state, lua_State* thread, int level);
		void EndInspection();
		void CollectFrames(lua_State* thread, int level);
		const Frame* FindFrame(int id) const;
		int AddContainer(Container container);
		// The value on top of the inspection's stack (popped).
		ScriptVariable TakeVariable(std::string name, std::string expression, int frame);
		// The key on top (kept) as a variable's name: Lua's shorthand where it has one.
		std::string DescribeKey();
		// Leaves one value on the inspection's stack, or nothing and the error.
		bool EvaluateToTop(int frame, const std::string& code, std::string& outError);

		static inline ScriptDebugger* s_Attached = nullptr;
		static inline std::vector<State> s_States;

		Listener* m_Listener = nullptr;
		std::map<std::string, std::map<int, Breakpoint>, std::less<>> m_Breakpoints;
		// By line, whether any script has a breakpoint there: most lines need no closer look.
		std::vector<bool> m_BreakpointLines;
		int m_NextBreakpointId = 1;
		bool m_StopOnErrors = false;
		bool m_PauseRequested = false;
		StepState m_Step;
		std::atomic<bool> m_Interrupted = false;
		std::atomic<bool> m_Stopped = false;

		// While inspecting.
		Scope<Inspection> m_Inspection;
		std::vector<Frame> m_Frames;
		std::vector<ScriptStackFrame> m_FrameInfos;
		std::vector<Container> m_Containers;
	};

}
