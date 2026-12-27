#include "AutomationTestUtils.h"
#include "TestUtils.h"

#include "Suevite/Automation/AutomationSession.h"
#include "Suevite/Automation/CommandRegistry.h"
#include "Suevite/Project/Project.h"
#include "Suevite/Renderer/PlayStatistics.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"
#include "Suevite/Scripting/ScriptEngine.h"
#include "Suevite/Scripting/ScriptErrorText.h"
#include "Suevite/Scripting/ScriptProfiler.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace Suevite;

namespace {

	using SueviteTest::Step;

	Entity AddScripted(Scene& scene, const std::string& name, const std::string& script)
	{
		Entity entity = scene.CreateEntity(name);
		entity.AddComponent<ScriptComponent>().Script = script;
		return entity;
	}

	size_t Count(std::string_view text, std::string_view part)
	{
		size_t count = 0;
		for (size_t at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size()))
			count++;
		return count;
	}

	// The errors of a scene with one entity running `body` (the class is A), after `frames` updates.
	std::vector<std::string> RunScript(SueviteTest::TempProject& project, const std::string& body, int frames = 2)
	{
		project.WriteFile("Assets/Case.lua", "local A = {}\n" + body + "\nreturn A\n");
		Scene scene;
		AddScripted(scene, "Case", "Assets/Case.lua");
		scene.OnRuntimeStart();
		for (int i = 0; i < frames; i++)
			scene.OnUpdate(Step);
		std::vector<std::string> errors = scene.GetScriptEngine()->GetErrors();
		scene.OnRuntimeStop();
		return errors;
	}

	struct ReaderScope
	{
		explicit ReaderScope(ScriptProfiler::Reader reader)
			: Reader(reader)
		{
			ScriptProfiler::SetEnabled(reader, true);
		}
		~ReaderScope() { ScriptProfiler::SetEnabled(Reader, false); }
		ScriptProfiler::Reader Reader;
	};

	const ScriptProfileRow* FindRow(const ScriptProfile& profile, std::string_view callback)
	{
		const auto it = std::ranges::find(profile.Rows, callback, &ScriptProfileRow::Callback);
		return it != profile.Rows.end() ? &*it : nullptr;
	}

}

TEST_SUITE("Script debugging")
{
	TEST_CASE("Error text keeps its context with the message and one traceback at the end")
	{
		const std::string traced = "boom\nstack traceback:\n\tA.lua:1: in main chunk";
		CHECK(ScriptErrorText::AddContext("boom", " (in X)") == "boom (in X)");
		CHECK(ScriptErrorText::AddContext(traced, " (in X)") == "boom (in X)\nstack traceback:\n\tA.lua:1: in main chunk");
		CHECK(ScriptErrorText::ContinueTraceback(traced, "called from", "stack traceback:\n\tB.lua:2: in main chunk") == traced + "\n\t(called from)\n\tB.lua:2: in main chunk");
		CHECK(ScriptErrorText::ContinueTraceback("boom", "called from", "stack traceback:\n\tB.lua:2: in main chunk") == "boom\nstack traceback:\n\tB.lua:2: in main chunk");
		CHECK(ScriptErrorText::ContinueTraceback(traced, "called from", "") == traced);
		const auto parts = ScriptErrorText::Split(traced);
		CHECK(parts.Message == "boom");
		CHECK(parts.Traceback == "stack traceback:\n\tA.lua:1: in main chunk");
		CHECK(ScriptErrorText::Split("boom").Message == "boom");
		CHECK(ScriptErrorText::Split("boom").Traceback.empty());
	}

	TEST_CASE("Every protected call reports one traceback, after what was running")
	{
		SueviteTest::TempProject project("ScriptTracebacks");
		REQUIRE(project.IsValid());
		project.WriteFile("Assets/Util.lua", "local U = {}\nfunction U.Fail(x) local y = x.a.b return y end\nreturn U\n");
		project.WriteFile("Assets/Broken.lua", "local x = nil\nlocal y = x.z\nreturn {}\n");

		struct Case
		{
			std::string Name;
			const char* Body;
			// The whole first line.
			const char* Message;
			std::vector<const char*> Frames;
		};
		const std::vector<Case> cases = {
			{ "callback", "local function inner() error('late') end\nfunction A:OnUpdate() inner() end", "Assets/Case.lua:2: late (in OnUpdate)", { "in function 'error'", "Assets/Case.lua:2: in upvalue 'inner'", "Assets/Case.lua:3: in " } },
			{ "binding", "function A:OnUpdate() self.Entity:SetComponent('Nope', {}) end", nullptr, { "in method 'SetComponent'", "Assets/Case.lua:2: in " } },
			{ "table", "function A:OnUpdate() error({}) end", "(error object is a table value) (in OnUpdate)", { "Assets/Case.lua:2: in " } },
			{ "tostring", "function A:OnUpdate() error(setmetatable({}, { __tostring = function() return 'custom' end })) end", "custom (in OnUpdate)", { "Assets/Case.lua:2: in " } },
			{ "failing tostring", "function A:OnUpdate() error(setmetatable({}, { __tostring = function() error('no') end })) end", "(error object is a table value whose __tostring failed) (in OnUpdate)", { "Assets/Case.lua:2: in " } },
			{ "nil", "function A:OnUpdate() error() end", "nil (in OnUpdate)", { "Assets/Case.lua:2: in " } },
			{ "metamethod", "setmetatable(A, { __index = function(_, key) if key == 'OnUpdate' then error('meta') end end })", "Assets/Case.lua:2: meta (finding OnUpdate)", { "Assets/Case.lua:2: in " } },
			{ "module function", "local U = require('Assets.Util')\nfunction A:OnUpdate() U.Fail({}) end", "Assets/Util.lua:2: attempt to index a nil value (field 'a') (in OnUpdate)", { "Assets/Util.lua:2: in ", "Assets/Case.lua:3: in " } },
			{ "module load", "function A:OnUpdate() require('Assets.Broken') end", "Assets/Broken.lua:2: attempt to index a nil value (local 'x') (in OnUpdate)", { "Assets/Broken.lua:2: in main chunk", "in function 'require'", "Assets/Case.lua:2: in " } },
			{ "coroutine start", "function A:OnUpdate()\nself:StartCoroutine(function() error('co') end)\nend", "Assets/Case.lua:3: co (in a coroutine) (in OnUpdate)", { "Assets/Case.lua:3: in ", "(the coroutine was started from)", "in method 'StartCoroutine'", "Assets/Case.lua:3: in " } },
			{ "handler", "function A:OnCreate() Events.On('Go', function() error('heard') end) end\nfunction A:OnUpdate() Events.Emit('Go') end", nullptr, { "Assets/Case.lua:2: in " } },
			{ "stack overflow", "local function deep() return 1 + deep() end\nfunction A:OnUpdate() deep() end", nullptr, { "Assets/Case.lua:2: in upvalue 'deep'", "Assets/Case.lua:3: in " } },
		};
		for (const Case& entry : cases)
		{
			CAPTURE(entry.Name);
			const std::vector<std::string> errors = RunScript(project, entry.Body);
			REQUIRE_FALSE(errors.empty());
			const std::string& error = errors.front();
			INFO(error);
			CHECK(Count(error, "stack traceback:") == 1);
			const auto [message, traceback] = ScriptErrorText::Split(error);
			if (entry.Message)
				CHECK(message == entry.Message);
			CHECK(message.ends_with(')'));
			size_t from = 0;
			for (const char* frame : entry.Frames)
			{
				from = traceback.find(frame, from);
				REQUIRE_MESSAGE(from != std::string_view::npos, frame);
				from++;
			}
		}

		// A later resume has no caller but the scheduler.
		const std::vector<std::string> resumed = RunScript(project, "function A:OnCreate() self:StartCoroutine(function() WaitFrames(1) error('later') end) end", 3);
		REQUIRE(resumed.size() == 1);
		CHECK(resumed[0].starts_with("Assets/Case.lua:2: later (in a coroutine of 'Case' ("));
		CHECK(Count(resumed[0], "stack traceback:") == 1);
		CHECK(resumed[0].find("started from") == std::string::npos);
	}

	TEST_CASE("A call that ran out and hid it says where it ran out")
	{
		SueviteTest::TempProject project("ScriptStopTraceback");
		REQUIRE(project.IsValid());
		Project::GetActive()->GetConfig().ScriptInstructionLimit = 200000;
		const std::string spin = "local function spin() while true do end end\n";
		for (const std::string& body : { spin + "function A:OnUpdate() pcall(spin) end",
										 spin + "function A:OnCreate() self:StartCoroutine(function() WaitFrames(1) pcall(spin) end) end" })
		{
			const std::vector<std::string> errors = RunScript(project, body, 3);
			REQUIRE(errors.size() == 1);
			INFO(errors[0]);
			CHECK(errors[0].find("ran 200000 instructions") != std::string::npos);
			CHECK(Count(errors[0], "stack traceback:") == 1);
			CHECK(errors[0].find("\tAssets/Case.lua:2: in ") != std::string::npos);
		}
	}

	TEST_CASE("The profiler counts calls and splits time between a call and what it causes")
	{
		SueviteTest::TempProject project("ScriptProfiler");
		REQUIRE(project.IsValid());
		project.WriteFile("Assets/Lib.lua", "return {}\n");
		project.WriteFile("Assets/Busy.lua", R"(local Busy = {}
local lib = require("Assets.Lib")
local function work(n) local x = 0 for i = 1, n do x = x + i % 7 end return x end
function Busy:OnCreate()
	Timer.Every(0.001, function() work(10) end)
	self:StartCoroutine(function() while true do WaitFrames(1) end end)
	Events.On("Ping", function(depth) work(200000) if depth > 0 then Events.Emit("Ping", depth - 1) end end)
end
function Busy:OnUpdate() Events.Emit("Ping", 1) end
return Busy
)");
		const auto run = [](int frames) {
			Scene scene;
			AddScripted(scene, "A", "Assets/Busy.lua");
			AddScripted(scene, "B", "Assets/Busy.lua");
			scene.OnRuntimeStart();
			for (int i = 0; i < frames; i++)
				scene.OnUpdate(Step);
			REQUIRE(scene.GetScriptEngine()->GetErrors().empty());
			const ScriptProfile profile = scene.GetScriptEngine()->GetProfiler().GetTotals();
			scene.OnRuntimeStop();
			return profile;
		};
		CHECK(run(3).Rows.empty());

		const ReaderScope reader(ScriptProfiler::Reader::Command);
		const ScriptProfile profile = run(10);
		CHECK(profile.Frames == 10);
		const auto calls = [&](std::string_view callback) {
			const ScriptProfileRow* row = FindRow(profile, callback);
			return row ? row->Calls : 0;
		};
		CHECK(calls("OnCreate") == 2);
		CHECK(calls("OnUpdate") == 20);
		CHECK(calls("class load") == 1);
		CHECK(calls("module load") == 1);
		// Each emit reaches both instances' handlers, and each of those emits once more.
		CHECK(calls("event 'Ping'") == 20 * (2 + 2 * 2));
		CHECK(calls("timer") >= 18);
		CHECK(calls("coroutine") == 2 + 20);
		// Callbacks a script lacks were looked for, not called.
		CHECK(calls("OnLateUpdate") == 0);

		const ScriptProfileRow& update = *FindRow(profile, "OnUpdate");
		const ScriptProfileRow& ping = *FindRow(profile, "event 'Ping'");
		CHECK(update.Script == "Assets/Busy.lua");
		CHECK(update.Function == "Assets/Busy.lua:9");
		CHECK(ping.Function == "Assets/Busy.lua:7");
		CHECK(FindRow(profile, "timer")->Function == "Assets/Busy.lua:5");
		CHECK(FindRow(profile, "coroutine")->Function == "Assets/Busy.lua:6");
		CHECK(FindRow(profile, "module load")->Script == "module 'Assets.Lib'");
		// Relations rather than times, which depend on the machine: the handlers do the work OnUpdate waits for.
		CHECK(update.SelfMilliseconds < update.TotalMilliseconds);
		CHECK(update.TotalMilliseconds >= ping.TotalMilliseconds);
		CHECK(ping.SelfMilliseconds > update.SelfMilliseconds);
		// Nested in itself, its time still counts once.
		CHECK(ping.SelfMilliseconds == doctest::Approx(ping.TotalMilliseconds).epsilon(0.001));
		CHECK(profile.Rows.front().Callback == "event 'Ping'");
		double self = 0.0;
		for (const ScriptProfileRow& row : profile.Rows)
		{
			self += row.SelfMilliseconds;
			CHECK(row.SelfMilliseconds <= row.TotalMilliseconds + 1e-9);
			CHECK(row.MaxMilliseconds <= row.TotalMilliseconds + 1e-9);
		}
		CHECK(profile.Milliseconds == doctest::Approx(self));

		const nlohmann::json json = ScriptProfileToJson(profile, 2);
		CHECK(json["callbacks"].size() == 2);
		CHECK(json["omitted"] == profile.Rows.size() - 2);
		CHECK(json["scripts"].size() == 2);
		CHECK(json["scripts"][0]["script"] == "Assets/Busy.lua");
	}

	TEST_CASE("A failing call is measured, and the profiler recovers")
	{
		SueviteTest::TempProject project("ScriptProfilerErrors");
		REQUIRE(project.IsValid());
		project.WriteFile("Assets/Bad.lua", "local B = {}\nfunction B:OnUpdate() Events.Emit('X') error('bad') end\nEvents.On('X', function() error('worse') end)\nreturn B\n");
		const ReaderScope reader(ScriptProfiler::Reader::Command);
		Scene scene;
		AddScripted(scene, "Bad", "Assets/Bad.lua");
		scene.OnRuntimeStart();
		scene.OnUpdate(Step);
		scene.OnUpdate(Step);
		ScriptProfiler& profiler = scene.GetScriptEngine()->GetProfiler();
		REQUIRE(FindRow(profiler.GetTotals(), "OnUpdate"));
		CHECK(FindRow(profiler.GetTotals(), "OnUpdate")->Calls == 1);
		// A script's top level owns this handler.
		REQUIRE(FindRow(profiler.GetTotals(), "event 'X'"));
		CHECK(FindRow(profiler.GetTotals(), "event 'X'")->Script == "Assets/Bad.lua");
		profiler.Reset();
		CHECK(profiler.GetTotals().Rows.empty());
		std::string result;
		CHECK(scene.GetScriptEngine()->ExecuteString("1 + 1", result));
		REQUIRE(profiler.GetTotals().Rows.size() == 1);
		CHECK(profiler.GetTotals().Rows[0].Script == "console");
		scene.OnRuntimeStop();
	}

	TEST_CASE("Looking a callback up may remove the instance it is for")
	{
		SueviteTest::TempProject project("ScriptProfilerRemoved");
		REQUIRE(project.IsValid());
		// Long enough to live on the heap, where ASan sees a stale read.
		const std::string script = "Assets/AScriptWhosePathDoesNotFitInAShortString.lua";
		project.WriteFile(script, R"(local A = {}
setmetatable(A, { __index = function(_, key)
	if key ~= "OnUpdate" then return nil end
	Scene.FindEntityByName("Gone"):AddComponent("Script", { Script = "" })
	return function() Removed = (Removed or 0) + 1 end
end })
return A
)");
		for (const bool measured : { false, true })
		{
			CAPTURE(measured);
			ScriptProfiler::SetEnabled(ScriptProfiler::Reader::Command, measured);
			Scene scene;
			AddScripted(scene, "Gone", script);
			scene.OnRuntimeStart();
			scene.OnUpdate(Step);
			scene.OnUpdate(Step);
			ScriptProfiler::SetEnabled(ScriptProfiler::Reader::Command, false);
			CHECK(scene.GetScriptEngine()->GetErrors().empty());
			std::string result;
			REQUIRE(scene.GetScriptEngine()->ExecuteString("Removed", result));
			CHECK(result == "1");
			if (measured)
			{
				const ScriptProfile profile = scene.GetScriptEngine()->GetProfiler().GetTotals();
				REQUIRE(FindRow(profile, "OnUpdate"));
				CHECK(FindRow(profile, "OnUpdate")->Script == script);
			}
			scene.OnRuntimeStop();
		}
	}

	TEST_CASE("Event names without end share one row past the limit")
	{
		SueviteTest::TempProject project("ScriptProfilerRows");
		REQUIRE(project.IsValid());
		const ReaderScope reader(ScriptProfiler::Reader::Command);
		Scene scene;
		scene.OnRuntimeStart();
		std::string result;
		REQUIRE_MESSAGE(scene.GetScriptEngine()->ExecuteString("for i = 1, 1200 do Events.Once('E' .. i, function() end) Events.Emit('E' .. i) end", result), result);
		const ScriptProfile profile = scene.GetScriptEngine()->GetProfiler().GetTotals();
		CHECK(profile.Rows.size() == ScriptProfiler::MaxRows + 1);
		const auto other = std::ranges::find(profile.Rows, "(other)", &ScriptProfileRow::Script);
		REQUIRE(other != profile.Rows.end());
		// All but the rows of the chunk and the first handlers.
		CHECK(other->Calls == 1200 - (ScriptProfiler::MaxRows - 1));
		scene.OnRuntimeStop();
	}

	TEST_CASE("The overlay shows the costliest callbacks of the last frames, and nothing old")
	{
		SueviteTest::TempProject project("ScriptProfilerOverlay");
		REQUIRE(project.IsValid());
		project.WriteFile("Assets/Tick.lua", "local T = {}\nfunction T:OnUpdate() end\nreturn T\n");
		Scene scene;
		AddScripted(scene, "Tick", "Assets/Tick.lua");
		scene.OnRuntimeStart();
		const auto update = [&](uint32_t frames) {
			for (uint32_t i = 0; i < frames; i++)
				scene.OnUpdate(Step);
		};
		{
			const ReaderScope reader(ScriptProfiler::Reader::Overlay);
			update(ScriptProfiler::RecentFrames);
			CHECK_FALSE(CollectPlayStatistics(scene, {}).Scripts);
			CHECK(FormatStatisticsText(CollectPlayStatistics(scene, {})).find("Scripts") == std::string::npos);
			update(1);
			const PlayStatistics statistics = CollectPlayStatistics(scene, {});
			REQUIRE(statistics.Scripts);
			CHECK(statistics.Scripts->Frames == ScriptProfiler::RecentFrames);
			REQUIRE(FindRow(*statistics.Scripts, "OnUpdate"));
			CHECK(FindRow(*statistics.Scripts, "OnUpdate")->Calls == ScriptProfiler::RecentFrames);
			const std::string text = FormatStatisticsText(statistics);
			CHECK(text.find("Scripts 0.") != std::string::npos);
			CHECK(text.find("  Tick.lua OnUpdate: 0.") != std::string::npos);
			CHECK(text.find("(1.0 calls)") != std::string::npos);
			CHECK(PlayStatisticsToJson(statistics)["scripts"]["callbacks"][0]["callback"] == "OnUpdate");
			// The command's totals are its own.
			CHECK(scene.GetScriptEngine()->GetProfiler().GetTotals().Rows.empty());
		}
		update(1);
		CHECK_FALSE(CollectPlayStatistics(scene, {}).Scripts);
		CHECK(PlayStatisticsToJson(CollectPlayStatistics(scene, {}))["scripts"].is_null());
		scene.OnRuntimeStop();
	}

	TEST_CASE("script.profile turns measuring on across plays, and script error events carry the call stack apart")
	{
		using nlohmann::json;
		using SueviteTest::Run;
		using SueviteTest::RunError;
		SueviteTest::TempProject project("ScriptProfileCommand");
		REQUIRE(project.IsValid());
		CommandRegistry registry;
		{
			AutomationSession session;
			project.WriteFile("Assets/Two.lua", "local T = {}\nfunction T:OnCreate() Events.On('Go', function() end) end\nfunction T:OnUpdate() Events.Emit('Go') self.N = (self.N or 0) + 1 if self.N == 3 then error('third') end end\nreturn T\n");
			Run(registry, session, "scene.new", { { "empty", true } });
			Run(registry, session, "entity.create", { { "name", "Two" } });
			Run(registry, session, "component.set", { { "entity", "Two" }, { "component", "Script" }, { "data", { { "Script", "Assets/Two.lua" } } } });
			CHECK(RunError(registry, session, "script.profile").find("not playing") != std::string::npos);
			CHECK(Run(registry, session, "script.profile", { { "enabled", true } }) == json{ { "enabled", true } });
			Run(registry, session, "play.start");
			const int64_t subscription = Run(registry, session, "events.subscribe", { { "types", json::array({ "scriptError" }) } })["subscription"];
			Run(registry, session, "play.step", { { "frames", 2 } });
			json profile = Run(registry, session, "script.profile", { { "limit", 1 }, { "reset", true } });
			CHECK(profile["enabled"] == true);
			CHECK(profile["frames"] == 2);
			CHECK(profile["callbacks"].size() == 1);
			CHECK(profile["omitted"] == 3);
			CHECK(profile["scripts"][0]["script"] == "Assets/Two.lua");
			// OnCreate, OnUpdate, the handler and the file.
			CHECK(profile["scripts"][0]["calls"] == 1 + 2 + 2 + 1);
			CHECK(profile["instructionLimit"] == ScriptEngine::GetInstructionLimit());
			CHECK(Run(registry, session, "script.profile")["frames"] == 0);

			Run(registry, session, "play.step", { { "frames", 4 } });
			profile = Run(registry, session, "script.profile", { { "enabled", false } });
			CHECK(profile["enabled"] == false);
			CHECK(profile["frames"] == 4);
			Run(registry, session, "play.step");
			CHECK(Run(registry, session, "script.profile")["frames"] == 4);

			const json events = Run(registry, session, "events.poll", { { "subscription", subscription } })["events"];
			REQUIRE(events.size() == 1);
			CHECK(events[0]["message"] == "Assets/Two.lua:3: third (in OnUpdate)");
			CHECK(events[0]["traceback"].get<std::string>().starts_with("stack traceback:\n"));
			CHECK(events[0]["traceback"].get<std::string>().find("Assets/Two.lua:3: in ") != std::string::npos);

			Run(registry, session, "play.stop");
			Run(registry, session, "play.start", { { "simulate", true } });
			CHECK(RunError(registry, session, "script.profile").find("Simulate") != std::string::npos);
			Run(registry, session, "script.profile", { { "enabled", true } });
			CHECK(ScriptProfiler::IsEnabled());
		}
		CHECK_FALSE(ScriptProfiler::IsEnabled());
	}
}
