#include "TestUtils.h"

#include "Suevite/Project/Project.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"
#include "Suevite/Scripting/ScriptDebugger.h"
#include "Suevite/Scripting/ScriptEngine.h"
#include "Suevite/Scripting/ScriptProfiler.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace Suevite;

namespace {

	using SueviteTest::Step;

	// Runs a function at each stop, which must let the script go on; past the last one it does so itself.
	class Client final : public ScriptDebugger::Listener
	{
	public:
		using Action = std::function<void(const ScriptStop&)>;

		Client() { REQUIRE(Debugger.Attach(*this)); }
		~Client() { Debugger.Detach(); }

		void WaitWhileStopped(const ScriptStop& stop) override
		{
			const ScriptStackFrame top = Debugger.GetFrames().empty() ? ScriptStackFrame{} : Debugger.GetFrames().front();
			Stops.push_back(stop);
			Lines.push_back(top.Line);
			if (Lines.size() <= Actions.size())
				Actions[Lines.size() - 1](stop);
			if (Debugger.IsStopped())
				Debugger.Continue();
		}
		void OnInterrupted() override
		{
			if (Interrupted)
				Interrupted();
		}
		void OnOutput(const std::string& text, const std::string&, int line) override { Output.push_back(std::to_string(line) + ": " + text); }

		Action StepBy(ScriptDebugger::Step step)
		{
			return [this, step](const ScriptStop&) { Debugger.StepOn(step); };
		}
		std::string Evaluate(const std::string& code, int frame = 1)
		{
			std::string error;
			const auto value = Debugger.Evaluate(frame, code, error);
			return value ? value->Value : "error: " + error;
		}
		// "name=value" for each variable of a scope of a frame.
		std::vector<std::string> List(const std::string& scope, int frame = 1)
		{
			std::vector<std::string> result;
			for (const ScriptScope& entry : Debugger.GetScopes(frame))
			{
				if (entry.Name != scope)
					continue;
				const auto variables = Debugger.GetVariables(entry.Reference);
				REQUIRE(variables);
				for (const ScriptVariable& variable : *variables)
					result.push_back(variable.Name + "=" + variable.Value);
			}
			return result;
		}
		int GetReference(const std::string& code)
		{
			std::string error;
			const auto value = Debugger.Evaluate(1, code, error);
			return value ? value->Reference : 0;
		}

		ScriptDebugger Debugger;
		std::vector<Action> Actions;
		std::function<void()> Interrupted;
		std::vector<ScriptStop> Stops;
		std::vector<int> Lines;
		std::vector<std::string> Output;
	};

	struct Game
	{
		Game(SueviteTest::TempProject& project, const std::string& source)
		{
			project.WriteFile("Assets/Case.lua", source);
			Play.CreateEntity("Case").AddComponent<ScriptComponent>().Script = "Assets/Case.lua";
		}
		~Game() { Play.OnRuntimeStop(); }

		void Run(int frames)
		{
			if (!m_Started)
				Play.OnRuntimeStart();
			m_Started = true;
			for (int i = 0; i < frames; i++)
				Play.OnUpdate(Step);
		}
		std::string Read(const std::string& expression)
		{
			std::string result;
			Play.GetScriptEngine()->ExecuteString(expression, result);
			return result;
		}

		Scene Play;

	private:
		bool m_Started = false;
	};

	constexpr const char* Steps = R"(local Case = {}
local function double(x)
	local result = x * 2
	return result
end
function Case:OnUpdate()
	local a = 1
	local b = double(a)

	-- a comment
	self.Total = (self.Total or 0) + b
end
function Case:OnLateUpdate()
	Late = true
end
return Case
)";

	using Lines = std::vector<int>;
	using Texts = std::vector<std::string>;

}

TEST_SUITE("Script debugger")
{
	TEST_CASE("Breakpoints go to lines with code, and say why when there are none")
	{
		SueviteTest::TempProject project("DebuggerLines");
		REQUIRE(project.IsValid());
		project.WriteFile("Assets/Case.lua", Steps);
		project.WriteFile("Assets/Broken.lua", "local x = \n");
		std::string error;
		CHECK(ScriptDebugger::GetBreakableLines("Assets/Case.lua", error) == Lines{ 1, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14, 15, 16 });
		CHECK(error.empty());

		ScriptDebugger debugger;
		const auto result = debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 7 }, { .Line = 9 }, { .Line = 10 }, { .Line = 99 }, { .Line = 3, .HitCondition = "often" } });
		REQUIRE(result.size() == 5);
		CHECK((result[0].Verified && result[0].Line == 7));
		CHECK((result[1].Verified && result[1].Line == 11));
		CHECK((result[2].Verified && result[2].Line == 11));
		CHECK(result[1].Id == result[2].Id);
		CHECK_FALSE(result[3].Verified);
		CHECK(result[3].Message.find("no code") != std::string::npos);
		CHECK_FALSE(result[4].Verified);
		CHECK(result[4].Message.find("hit condition") != std::string::npos);
		CHECK(debugger.SetBreakpoints("Assets/Broken.lua", { { .Line = 1 } })[0].Message.starts_with("Assets/Broken.lua:"));
		CHECK(debugger.SetBreakpoints("Assets/None.lua", { { .Line = 1 } })[0].Message.find("cannot read") != std::string::npos);
		CHECK(debugger.SetBreakpoints("../None.lua", { { .Line = 1 } })[0].Message.find("outside the project") != std::string::npos);
	}

	TEST_CASE("A breakpoint stops, steps follow the calls, and detaching lets go")
	{
		SueviteTest::TempProject project("DebuggerSteps");
		REQUIRE(project.IsValid());
		Game game(project, Steps);
		using enum ScriptDebugger::Step;
		const auto run = [&](ScriptDebugger::Step first, int line, int frames = 1) {
			Client client;
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = line } });
			client.Actions = { [&, first](const ScriptStop&) {
								  client.Debugger.SetBreakpoints("Assets/Case.lua", {});
								  client.Debugger.StepOn(first);
							  },
							   client.StepBy(first) };
			game.Run(frames);
			CHECK(client.Stops.front().Reason == ScriptStopReason::Breakpoint);
			CHECK(client.Stops.front().BreakpointId > 0);
			CHECK(game.Play.GetScriptEngine()->GetErrors().empty());
			return client.Lines;
		};
		CHECK(run(Over, 7) == Lines{ 7, 8, 11 });
		CHECK(run(Into, 8) == Lines{ 8, 3, 4 });
		CHECK(run(Out, 3) == Lines{ 3, 11 });
		// The end of the callback ends the step: OnLateUpdate is not a caller.
		CHECK(run(Over, 11, 2) == Lines{ 11, 12 });
		CHECK(run(Out, 7, 2) == Lines{ 7 });
		// But the next thing that runs.
		CHECK(run(Into, 12) == Lines{ 12, 14, 15 });
		CHECK(game.Read("Late") == "true");
	}

	TEST_CASE("A stop shows the call stack, locals, upvalues and globals, and can change them")
	{
		SueviteTest::TempProject project("DebuggerVariables");
		REQUIRE(project.IsValid());
		Game game(project, R"(local Case = {}
local up = "upvalue"
Shared = 7
local function inner(first, ...)
	local first = first + 1
	local list = { 10, 20, 30, name = "x", ["two words"] = true, [2.5] = false }
	local text = "tab\t\"q\" \xff é"
	local nothing
	Result = first .. up
	return list
end
function Case:OnUpdate()
	inner(1, "extra", nil, 5)
end
return Case
)");
		Client client;
		client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 9 } });
		client.Actions = { [&](const ScriptStop&) {
			const auto& frames = client.Debugger.GetFrames();
			REQUIRE(frames.size() == 2);
			CHECK(frames[0].Name == "inner");
			CHECK((frames[1].Script == "Assets/Case.lua" && frames[1].Line == 13));
			CHECK(client.List("Locals") == Texts{ "first=2", "list={...} (#3)", "text=\"tab\\t\\\"q\\\" \\255 é\"", "nothing=nil", "...[1]=\"extra\"", "...[2]=nil", "...[3]=5" });
			CHECK(client.List("Upvalues") == Texts{ "up=\"upvalue\"" });
			CHECK(client.List("Locals", 2).size() == 1);
			const auto globals = client.List("Globals");
			CHECK(std::ranges::find(globals, "Shared=7") != globals.end());

			const int list = client.GetReference("list");
			Texts entries;
			const auto listed = client.Debugger.GetVariables(list);
			REQUIRE(listed);
			for (const ScriptVariable& variable : *listed)
				entries.push_back(variable.Name + "=" + variable.Value + " " + variable.Expression);
			CHECK(entries == Texts{ "[1]=10 list[1]", "[2]=20 list[2]", "[2.5]=false list[2.5]", "[3]=30 list[3]", "[\"two words\"]=true list[\"two words\"]", "name=\"x\" list.name" });

			// Expressions see the frame's variables, the last of a name; a nil local hides a global.
			CHECK(client.Evaluate("first + #list + Shared") == "12");
			CHECK(client.Evaluate("nothing") == "nil");
			CHECK(client.Evaluate("self.Entity.Name", 2) == "\"Case\"");
			CHECK(client.Evaluate("self.Entity", 2).starts_with("Entity(Case, "));
			CHECK(client.Evaluate("first", 0) == "nil");
			CHECK(client.Evaluate("first =", 1).starts_with("error: (debugger):1:"));
			CHECK(client.Evaluate("error('no')").starts_with("error: (debugger):1: no"));
			CHECK(client.Evaluate("1", 9) == "error: no such frame");

			// Assignments reach the script.
			CHECK(client.Evaluate("first = 40") == "nil");
			CHECK(client.Evaluate("Made = 'global'") == "nil");
			std::string error;
			const int upvalues = client.Debugger.GetScopes(1)[1].Reference;
			REQUIRE(client.Debugger.SetVariable(upvalues, "up", "'new' .. first", error));
			REQUIRE(client.Debugger.SetVariable(list, "[1]", "{ 5 }", error));
			CHECK(client.Evaluate("list[1][1]") == "5");
			CHECK_FALSE(client.Debugger.SetVariable(list, "[9]", "1", error));
			CHECK(error.find("[9]") != std::string::npos);
			CHECK_FALSE(client.Debugger.GetVariables(9999));
		} };
		game.Run(1);
		CHECK(client.Lines == Lines{ 9 });
		CHECK(game.Read("Result") == "40new40");
		CHECK(game.Read("Made") == "global");
		CHECK_FALSE(client.Debugger.GetVariables(1));
		std::string error;
		CHECK_FALSE(client.Debugger.Evaluate(0, "1", error));
	}

	TEST_CASE("Conditions, hit counts and log points decide what a breakpoint does")
	{
		SueviteTest::TempProject project("DebuggerConditions");
		REQUIRE(project.IsValid());
		const std::string source = "local Case = {}\nfunction Case:OnUpdate()\n\tfor i = 1, 6 do\n\t\tlocal x = i * 10\n\tend\nend\nreturn Case\n";
		const auto run = [&](ScriptBreakpoint breakpoint, Client& client) {
			Game game(project, source);
			breakpoint.Line = 4;
			CHECK(client.Debugger.SetBreakpoints("Assets/Case.lua", { breakpoint })[0].Verified);
			Texts values;
			client.Actions.assign(10, [&](const ScriptStop&) { values.push_back(client.Evaluate("i")); });
			game.Run(1);
			CHECK(game.Play.GetScriptEngine()->GetErrors().empty());
			client.Stops.clear();
			client.Lines.clear();
			client.Debugger.SetBreakpoints("Assets/Case.lua", {});
			return values;
		};
		Client client;
		CHECK(run({ .Condition = "i % 2 == 0" }, client) == Texts{ "2", "4", "6" });
		CHECK(run({ .HitCondition = "3" }, client) == Texts{ "3" });
		CHECK(run({ .HitCondition = " > 4 " }, client) == Texts{ "5", "6" });
		CHECK(run({ .HitCondition = "<=2" }, client) == Texts{ "1", "2" });
		CHECK(run({ .HitCondition = "%3" }, client) == Texts{ "3", "6" });
		// Hits are those where the condition holds.
		CHECK(run({ .Condition = "i > 2", .HitCondition = "2" }, client) == Texts{ "4" });
		CHECK(client.Output.empty());
		CHECK(run({ .Condition = "i < 3", .LogMessage = "i is {i}, twice {i * 2}; {nope.x} {" }, client).empty());
		REQUIRE(client.Output.size() == 2);
		CHECK(client.Output[0].starts_with("4: i is 1, twice 2; <"));
		CHECK(client.Output[0].ends_with("> {"));

		// A condition that fails stops, and says so.
		Game game(project, source);
		client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 4, .Condition = "i.x.y" } });
		client.Actions = { [&](const ScriptStop& stop) {
			CHECK(stop.Text.find("i.x.y") != std::string::npos);
			client.Debugger.SetBreakpoints("Assets/Case.lua", {});
		} };
		game.Run(1);
		CHECK(client.Stops.size() == 1);
	}

	TEST_CASE("Setting a file's breakpoints again keeps the hits of those that did not change")
	{
		SueviteTest::TempProject project("DebuggerHits");
		REQUIRE(project.IsValid());
		Game game(project, "local Case = {}\nfunction Case:OnUpdate()\n\tlocal x = 1\n\tlocal y = 2\nend\nreturn Case\n");
		Client client;
		const ScriptBreakpoint third{ .Line = 3, .HitCondition = "3" };
		const int id = client.Debugger.SetBreakpoints("Assets/Case.lua", { third })[0].Id;
		game.Run(2);
		CHECK(client.Debugger.SetBreakpoints("Assets/Case.lua", { third, { .Line = 4, .HitCondition = "99" } })[0].Id == id);
		game.Run(1);
		CHECK(client.Lines == Lines{ 3 });
	}

	TEST_CASE("Errors stop where they are raised, once, and only those no pcall catches")
	{
		SueviteTest::TempProject project("DebuggerErrors");
		REQUIRE(project.IsValid());
		struct Case
		{
			const char* Body;
			int Line;
			const char* Text;
		};
		for (const Case& entry : {
				 Case{ "local function deep(v) return v.x.y end\nfunction Case:OnUpdate() deep({}) end", 2, "nil value" },
				 Case{ "function Case:OnCreate()\nself:StartCoroutine(function() local v = 1 WaitFrames(1) error('later') end) end", 3, "later" },
				 // Raised again in the starter, which is not another error.
				 Case{ "function Case:OnUpdate()\nself:StartCoroutine(function() local v = 1 error('now') end) end", 3, "now" },
				 Case{ "function Case:OnUpdate()\nlocal v = 1\nwhile true do end end", 4, "instructions" },
				 Case{ "local function more(v) return 1 + more(v) end\nfunction Case:OnUpdate() more(1) end", 2, "stack overflow" },
			 })
		{
			INFO(entry.Body);
			// Deep recursion would reach the limit before the end of the stack.
			Project::GetActive()->GetConfig().ScriptInstructionLimit = std::string_view(entry.Text) == "stack overflow" ? 0 : 200000;
			Game game(project, std::string("local Case = {}\n") + entry.Body + "\nreturn Case\n");
			Client client;
			client.Debugger.SetStopOnErrors(true);
			client.Actions = { [&](const ScriptStop& stop) {
				CHECK(stop.Reason == ScriptStopReason::Error);
				CAPTURE(stop.Text);
				CHECK(stop.Text.find(entry.Text) != std::string::npos);
				CHECK(stop.Text.find("traceback") == std::string::npos);
				const auto& frames = client.Debugger.GetFrames();
				const auto top = std::ranges::find(frames, "Assets/Case.lua", &ScriptStackFrame::Script);
				REQUIRE(top != frames.end());
				CHECK(top->Line == entry.Line);
				CHECK(client.Evaluate("v ~= nil", top->Id) == "true");
			} };
			game.Run(3);
			CHECK(client.Stops.size() == 1);
			CHECK(game.Play.GetScriptEngine()->GetErrors().size() == 1);
		}

		Game game(project, "local Case = {}\nfunction Case:OnUpdate() pcall(error, 'caught') end\nreturn Case\n");
		Client client;
		client.Debugger.SetStopOnErrors(true);
		game.Run(2);
		CHECK(client.Stops.empty());
	}

	TEST_CASE("Coroutines are stopped and stepped through, those started before attaching too")
	{
		SueviteTest::TempProject project("DebuggerCoroutines");
		REQUIRE(project.IsValid());
		Game game(project, R"(local Case = {}
function Case:OnCreate()
	self:StartCoroutine(function()
		while true do
			local before = true
			WaitFrames(2)
			local after = true
		end
	end)
	self.Own = coroutine.create(function()
		local inside = 1
		coroutine.yield()
	end)
end
function Case:OnUpdate()
	if self.Own then
		coroutine.resume(self.Own)
		self.Own = nil
	end
end
return Case
)");
		SUBCASE("a waiting coroutine is stepped over the wait")
		{
			game.Run(1);
			Client client;
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 5 } });
			client.Actions.assign(3, client.StepBy(ScriptDebugger::Step::Over));
			game.Run(8);
			REQUIRE(client.Lines.size() >= 3);
			CHECK(Lines(client.Lines.begin(), client.Lines.begin() + 3) == Lines{ 5, 6, 7 });
		}
		SUBCASE("the stack goes on with the code that resumed it")
		{
			Client client;
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 11 } });
			client.Actions = { [&](const ScriptStop&) {
				const auto& frames = client.Debugger.GetFrames();
				Lines lines;
				for (const ScriptStackFrame& frame : frames)
				{
					if (!frame.Script.empty())
						lines.push_back(frame.Line);
				}
				CHECK(lines == Lines{ 11, 17 });
				CHECK(client.Evaluate("self.Own ~= nil", frames.back().Id) == "true");
			} };
			game.Run(1);
			CHECK(client.Lines == Lines{ 11 });
		}
	}

	TEST_CASE("Pausing works inside an endless loop, and evaluated code cannot hang or stop itself")
	{
		SueviteTest::TempProject project("DebuggerPause");
		REQUIRE(project.IsValid());
		// Without the limit, so nothing but the debugger ends the loop.
		Project::GetActive()->GetConfig().ScriptInstructionLimit = 0;
		Game game(project, "local Case = {}\nfunction Helper() return 5 end\nfunction Case:OnUpdate()\n\tlocal go = true\n\twhile go do\n\t\tself.N = 1\n\tend\nend\nreturn Case\n");
		Client client;
		// Not at once: by then the script is in its loop.
		int interruptions = 0;
		client.Interrupted = [&]() {
			if (++interruptions < 50)
				client.Debugger.Interrupt();
			else
				client.Debugger.Pause();
		};
		client.Actions = { [&](const ScriptStop& stop) {
			CHECK(stop.Reason == ScriptStopReason::Pause);
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 2 } });
			CHECK(client.Evaluate("Helper()") == "5");
			CHECK(client.Evaluate("while true do end").find("endless loop") != std::string::npos);
			CHECK(client.Evaluate("while true do pcall(function() while true do end end) end").find("endless loop") != std::string::npos);
			CHECK(client.Evaluate("go = false") == "nil");
		} };
		client.Debugger.Interrupt();
		game.Run(1);
		CHECK(client.Stops.size() == 1);
		CHECK(game.Play.GetScriptEngine()->GetErrors().empty());
	}

	TEST_CASE("Expressions are ended in whatever thread they loop: an existing coroutine, or the stopped one")
	{
		SueviteTest::TempProject project("DebuggerEvaluationThreads");
		REQUIRE(project.IsValid());
		const std::string source = R"(local Case = {}
function Case:OnCreate()
	Spin = false
	Endless = coroutine.create(function() while true do end end)
	Guarded = coroutine.create(function() while true do pcall(function() while true do end end) end end)
	Handled = 0
	self.OnSpin = Events.On("Spin", function() while Spin do end Handled = Handled + 1 end)
end
function Case:OnUpdate()
	local x = 1
end
return Case
)";
		for (const uint32_t limit : { 0u, 200000u })
		{
			CAPTURE(limit);
			Project::GetActive()->GetConfig().ScriptInstructionLimit = limit;
			project.WriteFile("Assets/Starts.lua", "Started = true\nwhile true do end\n");
			Game game(project, source);
			Client client;
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 10, .HitCondition = "1" } });
			client.Actions = { [&](const ScriptStop&) {
				CHECK(client.Evaluate("select(2, coroutine.resume(Endless))").find("endless loop") != std::string::npos);
				CHECK(client.Evaluate("select(2, coroutine.resume(Guarded))").find("endless loop") != std::string::npos);
				CHECK(client.Evaluate("Events.Emit('Spin')") == "1");
				CHECK(client.Evaluate("Handled") == "1");
				client.Evaluate("Spin = true");
				client.Evaluate("Events.Emit('Spin')");
				CHECK(client.Evaluate("Handled") == "1");
				client.Evaluate("Spin = false");
				// The engine starts scripts on the main thread, which is the stopped one.
				client.Evaluate("Scene.CreateEntity('Starts'):AddComponent('Script', { Script = 'Assets/Starts.lua' })");
			} };
			game.Run(3);
			CHECK(client.Stops.size() == 1);
			// The handler and the new script failed, as any of theirs; the coroutines only in the expressions.
			const auto& errors = game.Play.GetScriptEngine()->GetErrors();
			CHECK(errors.size() == 2);
			for (const std::string& error : errors)
				CHECK(error.find("endless loop") != std::string::npos);
			CHECK(errors.back().find("Assets/Starts.lua:2:") != std::string::npos);
			CHECK(game.Read("Started") == "true");
		}
	}

	TEST_CASE("Breakpoints reach coroutines the script made itself before attaching, and those an expression made")
	{
		SueviteTest::TempProject project("DebuggerOwnCoroutines");
		REQUIRE(project.IsValid());
		const std::string source = R"(local Case = {}
function Case:OnCreate()
	Body = function()
		local inside = 1
		coroutine.yield()
		inside = 2
	end
	Made = coroutine.create(Body)
	Wrapped = coroutine.wrap(Body)
	Wrapped()
end
function Case:OnUpdate()
	local x = 1
	if Go then
		Go = false
		coroutine.resume(Made)
		Wrapped()
	end
end
return Case
)";
		for (const uint32_t limit : { 0u, 200000u })
		{
			CAPTURE(limit);
			Project::GetActive()->GetConfig().ScriptInstructionLimit = limit;
			Game game(project, source);
			game.Run(1);
			Client client;
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 4 }, { .Line = 6 } });
			game.Read("(function() Go = true end)()");
			game.Run(1);
			CHECK(client.Lines == Lines{ 4, 6 });

			client.Lines.clear();
			client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 13, .HitCondition = "1" }, { .Line = 4 } });
			client.Actions = { [&](const ScriptStop&) {
				client.Evaluate("Made = coroutine.create(Body)");
				client.Evaluate("Wrapped = function() end");
				client.Evaluate("Go = true");
			} };
			game.Run(1);
			CHECK(client.Lines == Lines{ 13, 4 });

			// And lets go of them.
			client.Debugger.Detach();
			client.Lines.clear();
			game.Read("(function() Made = coroutine.create(Body) Go = true end)()");
			game.Run(1);
			CHECK(client.Lines.empty());
			CHECK(game.Play.GetScriptEngine()->GetErrors().empty());
		}
	}

	TEST_CASE("A stop costs the script nothing of its limit, and the profiler does not count it")
	{
		SueviteTest::TempProject project("DebuggerLimits");
		REQUIRE(project.IsValid());
		Project::GetActive()->GetConfig().ScriptInstructionLimit = 200000;
		Game game(project, "local Case = {}\nfunction Case:OnUpdate()\n\tlocal x = 1\nend\nreturn Case\n");
		ScriptProfiler::SetEnabled(ScriptProfiler::Reader::Command, true);
		Client client;
		client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 3 } });
		client.Actions = { [&](const ScriptStop&) {
			CHECK(client.Evaluate("(function() local n = 0 for i = 1, 1000000 do n = n + 1 end return n end)()") == "1000000");
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
		} };
		game.Run(1);
		ScriptProfiler::SetEnabled(ScriptProfiler::Reader::Command, false);
		CHECK(client.Stops.size() == 1);
		CHECK(game.Play.GetScriptEngine()->GetErrors().empty());
		CHECK(game.Play.GetScriptEngine()->GetProfiler().GetTotals().Milliseconds < 300.0);
	}

	TEST_CASE("Detaching inside a stop resumes the script and stops nothing more")
	{
		SueviteTest::TempProject project("DebuggerDetach");
		REQUIRE(project.IsValid());
		Game game(project, Steps);
		ScriptDebugger other;
		Client client;
		CHECK_FALSE(other.Attach(client));
		client.Debugger.SetBreakpoints("Assets/Case.lua", { { .Line = 7 }, { .Line = 8 } });
		client.Actions = { [&](const ScriptStop&) { client.Debugger.Detach(); } };
		game.Run(3);
		CHECK(client.Lines == Lines{ 7 });
		CHECK_FALSE(client.Debugger.IsStopped());
		CHECK(game.Read("Late") == "true");
		CHECK(other.Attach(client));
		other.Detach();
	}
}
