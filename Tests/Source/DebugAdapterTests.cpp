#include "AutomationTestUtils.h"
#include "TestUtils.h"

#include "Suevite/Automation/DebugAdapter.h"
#include "Suevite/Automation/DebugAdapterServer.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Core/Platform.h"
#include "Suevite/Project/Project.h"
#include "Suevite/Scene/Entity.h"
#include "Suevite/Scene/Scene.h"
#include "Suevite/Scripting/ScriptEngine.h"

#include <doctest/doctest.h>

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <deque>
#include <string>
#include <thread>
#include <vector>

using namespace Suevite;
using json = nlohmann::json;
using SueviteTest::Contains;

namespace {

	constexpr const char* Script = "local Case = {}\nfunction Case:OnUpdate()\n\tlocal x = { 1, 2 }\n\tself.Sum = x[1] + x[2]\n\tTotal = self.Sum\nend\nreturn Case\n";

	json Request(int sequence, const std::string& command, json arguments = json::object())
	{
		return { { "seq", sequence }, { "type", "request" }, { "command", command }, { "arguments", std::move(arguments) } };
	}

	std::string Frame(const json& message)
	{
		const std::string text = message.dump();
		return fmt::format("Content-Length: {}\r\n\r\n{}", text.size(), text);
	}

	// An adapter whose client sends the queued requests, one each time it is served, and lets go when they run out.
	struct Client
	{
		json Ask(const std::string& command, json arguments = json::object())
		{
			const int sequence = ++m_Sequence;
			Adapter.Handle(Request(sequence, command, std::move(arguments)));
			const auto answer = std::ranges::find_if(Sent, [&](const json& message) { return message["type"] == "response" && message["request_seq"] == sequence; });
			return answer == Sent.end() ? json() : *answer;
		}
		json Find(const std::string& event) const
		{
			const auto found = std::ranges::find_if(Sent, [&](const json& message) { return message.value("event", "") == event; });
			return found == Sent.end() ? json() : (*found)["body"];
		}

		std::vector<json> Sent;
		std::deque<std::function<void()>> Stopped;
		ScriptDebugger Debugger;
		DebugAdapter Adapter{ Debugger, { [this](const json& message) { Sent.push_back(message); }, [this](bool) {
											 if (Stopped.empty())
											 {
												 Debugger.Detach();
												 return;
											 }
											 const auto next = std::move(Stopped.front());
											 Stopped.pop_front();
											 next(); } } };

	private:
		int m_Sequence = 0;
	};

	Scope<Scene> MakeGame(SueviteTest::TempProject& project, const std::string& source = Script)
	{
		project.WriteFile("Assets/Case.lua", source);
		auto scene = CreateScope<Scene>();
		scene->CreateEntity("Case").AddComponent<ScriptComponent>().Script = "Assets/Case.lua";
		return scene;
	}

}

TEST_SUITE("Debug adapter")
{
	TEST_CASE("Messages come out of any split of the stream, and nothing but the protocol's headers is taken")
	{
		const std::string stream = "Content-Length: 2\r\n\r\n{}Content-Type: application/json\r\nContent-Length: 7\r\n\r\n[1,2,3]Content-Length: 0\r\n\r\n";
		for (size_t size = 1; size <= stream.size(); size++)
		{
			DebugMessageReader reader;
			std::vector<std::string> messages;
			std::string error;
			for (size_t at = 0; at < stream.size(); at += size)
			{
				reader.Append(std::string_view(stream).substr(at, size));
				while (auto message = reader.Next(error))
					messages.push_back(*message);
			}
			CHECK(error.empty());
			CHECK(messages == std::vector<std::string>{ "{}", "[1,2,3]", "" });
		}
		for (const std::string& bad : {
				 std::string("POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}"),
				 std::string("G"),
				 std::string("content-length: 2\r\n\r\n{}"),
				 std::string("Content-Length: 2\r\nOrigin: x\r\n\r\n{}"),
				 std::string("Content-Length: 2\r\nContent-Length: 2\r\n\r\n{}"),
				 std::string("Content-Length: -1\r\n\r\n"),
				 std::string("Content-Length: 2x\r\n\r\n{}"),
				 std::string("Content-Length: \r\n\r\n"),
				 std::string("Content-Length: 99999999999999999999999\r\n\r\n"),
				 std::string("Content-Length: 101\r\n\r\n"),
				 std::string("Content-Type: json\r\n\r\n{}"),
				 "Content-Length: 2" + std::string(300, ' '),
			 })
		{
			CAPTURE(bad);
			DebugMessageReader reader;
			reader.SetMaxMessageBytes(100);
			reader.Append(bad);
			std::string error;
			CHECK_FALSE(reader.Next(error));
			CHECK_FALSE(error.empty());
		}
	}

	TEST_CASE("Only an attach with the token gets in")
	{
		using Access = DebugAdapter::Access;
		const auto check = [](const json& message) { return DebugAdapter::CheckAccess(message, "secret"); };
		CHECK(check(Request(1, "initialize")) == Access::Harmless);
		CHECK(check(Request(1, "attach", { { "token", "secret" } })) == Access::Granted);
		for (const json& refused : { Request(1, "attach"), Request(1, "attach", { { "token", "Secret" } }), Request(1, "attach", { { "token", 5 } }), Request(1, "attach", { { "token", "secret2" } }), Request(1, "evaluate", { { "token", "secret" } }), json(), json::array(), json{ { "command", "attach" } }, json{ { "type", "request" }, { "command", "attach" }, { "arguments", "secret" } } })
			CHECK(check(refused) == Access::Refused);
		CHECK(DebugAdapter::CheckAccess(Request(1, "attach", { { "token", "" } }), "") == Access::Refused);
	}

	TEST_CASE("A session as a client has it: breakpoints, a stop, variables, steps, the end")
	{
		SueviteTest::TempProject project("DebugAdapterSession");
		REQUIRE(project.IsValid());
		const auto scene = MakeGame(project);
		Client client;
		CHECK(client.Ask("threads")["success"] == false);
		CHECK(client.Ask("initialize")["body"]["supportsConfigurationDoneRequest"] == true);
		CHECK(client.Find("initialized").is_null());
		CHECK(client.Ask("attach")["success"] == true);
		CHECK_FALSE(client.Find("initialized").is_null());
		CHECK(client.Ask("attach")["success"] == false);

		const std::string path = FileSystem::PathToUtf8(Project::ResolvePath("Assets/Case.lua"));
		json answer = client.Ask("setBreakpoints", { { "source", { { "path", path } } }, { "breakpoints", { { { "line", 3 } }, { { "line", 40 } } } } });
		CHECK(answer["body"]["breakpoints"][0]["verified"] == true);
		CHECK(answer["body"]["breakpoints"][1]["verified"] == false);
		CHECK(Contains(answer["body"]["breakpoints"][1]["message"].get<std::string>(), "no code"));
		answer = client.Ask("breakpointLocations", { { "source", { { "path", "Assets/Case.lua" } } }, { "line", 1 }, { "endLine", 4 } });
		CHECK(answer["body"]["breakpoints"].size() == 4);
		CHECK(client.Ask("setExceptionBreakpoints", { { "filters", { "uncaught" } } })["success"] == true);
		CHECK(client.Ask("configurationDone")["success"] == true);
		CHECK(client.Ask("threads")["body"]["threads"][0]["id"] == 1);
		CHECK(Contains(client.Ask("stackTrace")["message"].get<std::string>(), "no script is stopped"));
		CHECK(client.Ask("nonsense")["success"] == false);
		client.Adapter.Handle(json::array());

		client.Stopped = {
			[&]() {
				CHECK(client.Find("stopped")["reason"] == "breakpoint");
				const json frames = client.Ask("stackTrace", { { "threadId", 1 } })["body"];
				CHECK(frames["totalFrames"] == 1);
				CHECK(frames["stackFrames"][0]["line"] == 3);
				CHECK(std::filesystem::equivalent(FileSystem::PathFromUtf8(frames["stackFrames"][0]["source"]["path"].get<std::string>()), Project::ResolvePath("Assets/Case.lua")));
				CHECK(client.Ask("stackTrace", { { "startFrame", 5 }, { "levels", 20 } })["body"]["stackFrames"].empty());
				CHECK(client.Ask("stackTrace", { { "startFrame", -5 } })["success"] == false);
				client.Ask("next");
			},
			[&]() {
				const json scopes = client.Ask("scopes", { { "frameId", 1 } })["body"]["scopes"];
				CHECK(scopes[0]["name"] == "Locals");
				const json locals = client.Ask("variables", { { "variablesReference", scopes[0]["variablesReference"] } })["body"]["variables"];
				const auto x = std::ranges::find_if(locals, [](const json& variable) { return variable["name"] == "x"; });
				REQUIRE(x != locals.end());
				CHECK((*x)["evaluateName"] == "x");
				CHECK(client.Ask("setVariable", { { "variablesReference", (*x)["variablesReference"] }, { "name", "[1]" }, { "value", "40" } })["body"]["value"] == "40");
				CHECK(client.Ask("evaluate", { { "expression", "x[1] + x[2]" }, { "frameId", 1 } })["body"]["result"] == "42");
				CHECK(client.Ask("evaluate", { { "expression", "x." }, { "frameId", 1 } })["success"] == false);
				CHECK(client.Ask("variables", { { "variablesReference", 9999 } })["success"] == false);
				CHECK(client.Ask("exceptionInfo")["success"] == false);
				client.Ask("disconnect");
				CHECK(client.Adapter.IsDone());
			}
		};
		scene->OnRuntimeStart();
		scene->OnUpdate(SueviteTest::Step);
		std::string changed;
		CHECK(scene->GetScriptEngine()->ExecuteString("Total", changed));
		CHECK(changed == "42");
		scene->OnUpdate(SueviteTest::Step);
		CHECK(client.Stopped.empty());
		CHECK_FALSE(client.Debugger.IsAttached());
		CHECK(scene->GetScriptEngine()->GetErrors().empty());
		std::string total;
		CHECK(scene->GetScriptEngine()->ExecuteString("Total", total));
		// The first frame's sum had the changed value; the second ran without a debugger.
		CHECK(total == "3");
		scene->OnRuntimeStop();
		// Every message has the next number.
		int sequence = 0;
		for (const json& message : client.Sent)
			CHECK(message["seq"] == ++sequence);
	}

	TEST_CASE("Lines count from 0 for a client that wants it, log points print, and an error says what it is")
	{
		SueviteTest::TempProject project("DebugAdapterLines");
		REQUIRE(project.IsValid());
		const auto scene = MakeGame(project, "local Case = {}\nfunction Case:OnUpdate()\n\tlocal x = 1\n\terror('broken')\nend\nreturn Case\n");
		Client client;
		client.Ask("initialize", { { "linesStartAt1", false } });
		client.Ask("attach");
		client.Ask("setExceptionBreakpoints", { { "filters", { "uncaught" } } });
		const json answer = client.Ask("setBreakpoints", { { "source", { { "path", "Assets/Case.lua" } } }, { "breakpoints", { { { "line", 2 }, { "logMessage", "at {self ~= nil}" } } } } });
		CHECK(answer["body"]["breakpoints"][0]["line"] == 2);
		client.Stopped = { [&]() {
			CHECK(client.Find("stopped")["reason"] == "exception");
			CHECK(Contains(client.Find("stopped")["text"].get<std::string>(), "broken"));
			CHECK(Contains(client.Ask("exceptionInfo")["body"]["description"].get<std::string>(), "broken"));
			client.Ask("continue");
		} };
		scene->OnRuntimeStart();
		scene->OnUpdate(SueviteTest::Step);
		CHECK(client.Stopped.empty());
		CHECK(client.Find("output")["output"] == "at true\n");
		CHECK(client.Find("output")["line"] == 2);
		scene->OnRuntimeStop();
	}

	TEST_CASE("The server lets one client with the token in, and a client that leaves lets the script go on")
	{
		SueviteTest::TempDirectory directory("DebugAdapterServer");
		SueviteTest::ScopedEnvVar userData(Platform::UserDataDirectoryVariable, FileSystem::PathToUtf8(directory.GetPath()));
		SueviteTest::TempProject project("DebugAdapterServerGame");
		REQUIRE(project.IsValid());
		const auto scene = MakeGame(project);

		DebugAdapterServer server;
		std::string error;
		REQUIRE_MESSAGE(server.Start(0, error), error);
		int idle = 0;
		server.SetIdle([&]() { idle++; });
		const auto file = AutomationToken::GetFile(server.GetPort(), error);
		REQUIRE(file);
		std::string token = FileSystem::ReadTextFile(*file).value_or("");
		REQUIRE(token.size() == 65);
		token.pop_back();
		{
			DebugAdapterServer second;
			CHECK_FALSE(second.Start(server.GetPort(), error));
			CHECK(FileSystem::ReadTextFile(*file) == token + "\n");
		}

		for (const std::string& opening : { Frame(Request(1, "attach", { { "token", std::string(64, '0') } })), Frame(Request(1, "threads")), Frame(json::array()) })
		{
			SueviteTest::LineClient intruder(server.GetPort());
			REQUIRE(intruder.SendBytes(opening + Frame(Request(2, "attach", { { "token", token } }))));
			const json refusal = intruder.ReadMessage();
			CHECK(refusal["success"] == false);
			CHECK_FALSE(Contains(refusal.dump(), token));
			CHECK(intruder.ReadMessage().is_null());
		}
		for (const std::string& opening : { std::string("GET / HTTP/1.1\r\n\r\n"), std::string("Content-Length: 1000000\r\n\r\n") })
		{
			SueviteTest::LineClient intruder(server.GetPort());
			REQUIRE(intruder.SendBytes(opening));
			CHECK(intruder.ReadLine().empty());
		}
		server.Update();
		CHECK_FALSE(server.IsAttached());

		// The client has a thread of its own, as this one is the game's.
		std::atomic<bool> done = false;
		std::vector<json> seen;
		bool turnedAway = false;
		std::thread thread([&]() {
			SueviteTest::LineClient client(server.GetPort());
			const auto readUntil = [&](const auto& wanted) {
				for (json message = client.ReadMessage(); !message.is_null(); message = client.ReadMessage())
				{
					seen.push_back(message);
					if (wanted(message))
						return;
				}
			};
			client.SendBytes(Frame(Request(1, "initialize")) + Frame(Request(2, "attach", { { "token", token } })) + Frame(Request(3, "setBreakpoints", { { "source", { { "path", "Assets/Case.lua" } } }, { "breakpoints", { { { "line", 4 } } } } })));
			readUntil([](const json& message) { return message.value("event", "") == "stopped"; });
			client.SendBytes(Frame(Request(4, "evaluate", { { "expression", "#x" }, { "frameId", 1 } })));
			readUntil([](const json& message) { return message.value("request_seq", 0) == 4; });
			SueviteTest::LineClient second(server.GetPort());
			turnedAway = second.ReadLine().empty();
			done = true;
			// Leaves without a word.
		});
		scene->OnRuntimeStart();
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while ((!done || server.IsAttached()) && std::chrono::steady_clock::now() < deadline)
		{
			server.Update();
			scene->OnUpdate(SueviteTest::Step);
		}
		thread.join();
		CHECK(done);
		CHECK(turnedAway);
		CHECK(idle > 0);
		CHECK_FALSE(server.IsAttached());
		REQUIRE_FALSE(seen.empty());
		CHECK(seen.back()["body"]["result"] == "2");
		scene->OnRuntimeStop();

		// A client that says nothing gives its place back.
		server.SetAttachTimeout(1);
		{
			SueviteTest::LineClient silent(server.GetPort());
			CHECK(silent.ReadLine().empty());
		}
		server.Stop();
		CHECK_FALSE(FileSystem::Exists(*file));
	}
}
