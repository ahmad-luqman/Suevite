#include "Suevite/Automation/DebugAdapter.h"

#include "Suevite/Automation/AutomationToken.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/Log.h"
#include "Suevite/Project/Project.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Suevite {

	namespace {

		using nlohmann::json;

		constexpr int ScriptThread = 1;
		constexpr const char* ErrorFilter = "uncaught";

		// A request that cannot be done, for its response.
		class RequestError : public std::runtime_error
		{
		public:
			using std::runtime_error::runtime_error;
		};

		std::string GetText(const json& object, const char* key)
		{
			const auto it = object.find(key);
			if (it == object.end() || it->is_null())
				return {};
			if (!it->is_string())
				throw RequestError(fmt::format("'{}' must be a string", key));
			return it->get<std::string>();
		}

		std::optional<int> GetInteger(const json& object, const char* key)
		{
			const auto it = object.find(key);
			if (it == object.end() || it->is_null())
				return std::nullopt;
			// Unsigned values past int64 convert to negative ones, which are out of range as well.
			const int64_t value = it->is_number_integer() ? it->get<int64_t>() : -1;
			if (value < 0 || value > std::numeric_limits<int>::max() - 1)
				throw RequestError(fmt::format("'{}' must be an integer that is not negative", key));
			return static_cast<int>(value);
		}

		int RequireInteger(const json& object, const char* key)
		{
			const std::optional<int> value = GetInteger(object, key);
			if (!value)
				throw RequestError(fmt::format("'{}' is missing", key));
			return *value;
		}

		// The project path of the file a client means. Relative paths are the project's already.
		std::string GetScript(const json& arguments)
		{
			const auto source = arguments.find("source");
			const std::string text = source != arguments.end() && source->is_object() ? GetText(*source, "path") : std::string();
			if (text.empty())
				throw RequestError("'source.path' is missing");
			if (!Project::GetActive())
				throw RequestError("the editor has no project open");
			const std::filesystem::path path = FileSystem::PathFromUtf8(text);
			return Project::MakeRelative(path.is_absolute() ? path : Project::ResolvePath(path));
		}

		json DescribeSource(const std::string& script)
		{
			const std::filesystem::path path = Project::ResolvePath(script);
			return { { "name", FileSystem::PathToUtf8(path.filename()) }, { "path", FileSystem::PathToUtf8(path.lexically_normal().make_preferred()) } };
		}

		json DescribeVariable(const ScriptVariable& variable, const char* valueKey)
		{
			json result = { { valueKey, variable.Value }, { "type", variable.Type }, { "variablesReference", variable.Reference } };
			if (!variable.Expression.empty())
				result["evaluateName"] = variable.Expression;
			return result;
		}

		json MakeResponse(const json& request)
		{
			return { { "type", "response" }, { "request_seq", request.value("seq", json(0)) }, { "command", request.value("command", json("")) } };
		}

		bool IsRequest(const json& message)
		{
			return message.is_object() && message.value("type", json()) == "request" && message.contains("command") && message["command"].is_string();
		}

	}

	std::optional<std::string> DebugMessageReader::Next(std::string& outError)
	{
		constexpr std::string_view LengthHeader = "Content-Length: ";
		constexpr std::string_view TypeHeader = "Content-Type: ";
		constexpr std::string_view LineEnd = "\r\n";
		// Decided by the first bytes, before anything waits for more.
		const auto startsLike = [&](std::string_view header) { return std::string_view(m_Buffer).starts_with(header.substr(0, m_Buffer.size())); };
		if (!startsLike(LengthHeader) && !startsLike(TypeHeader))
		{
			outError = "this port speaks the Debug Adapter Protocol";
			return std::nullopt;
		}
		const size_t headerEnd = m_Buffer.find("\r\n\r\n");
		if (std::min(headerEnd, m_Buffer.size()) > MaxHeaderBytes)
		{
			outError = "a message header is too long";
			return std::nullopt;
		}
		if (headerEnd == std::string::npos)
			return std::nullopt;

		std::optional<size_t> length;
		std::string_view header = std::string_view(m_Buffer).substr(0, headerEnd);
		while (!header.empty())
		{
			const std::string_view line = header.substr(0, header.find(LineEnd));
			header.remove_prefix(std::min(line.size() + LineEnd.size(), header.size()));
			if (line.starts_with(TypeHeader))
				continue;
			size_t value = 0;
			const std::string_view digits = line.starts_with(LengthHeader) ? line.substr(LengthHeader.size()) : std::string_view();
			const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
			if (length || digits.empty() || error != std::errc() || end != digits.data() + digits.size())
			{
				outError = "a message header is not the Debug Adapter Protocol's";
				return std::nullopt;
			}
			length = value;
		}
		if (!length || *length > m_MaxMessageBytes)
		{
			outError = length ? fmt::format("a message of {} bytes is over the limit of {}", *length, m_MaxMessageBytes) : "a message has no Content-Length";
			return std::nullopt;
		}
		const size_t start = headerEnd + 2 * LineEnd.size();
		if (m_Buffer.size() - start < *length)
			return std::nullopt;
		std::string message = m_Buffer.substr(start, *length);
		m_Buffer.erase(0, start + *length);
		return message;
	}

	DebugAdapter::DebugAdapter(ScriptDebugger& debugger, Host host)
		: m_Debugger(debugger)
		, m_Host(std::move(host))
	{
	}

	DebugAdapter::~DebugAdapter()
	{
		Close();
	}

	void DebugAdapter::Close()
	{
		m_Done = true;
		if (!m_Attached)
			return;
		m_Attached = false;
		m_Debugger.Detach();
		SV_CORE_INFO("Script debugger: detached");
	}

	DebugAdapter::Access DebugAdapter::CheckAccess(const json& message, std::string_view token)
	{
		if (!IsRequest(message))
			return Access::Refused;
		const std::string& command = message["command"].get_ref<const std::string&>();
		if (command == "initialize" || command == "disconnect")
			return Access::Harmless;
		if (command != "attach" || !message.contains("arguments") || !message["arguments"].is_object())
			return Access::Refused;
		const json sent = message["arguments"].value("token", json());
		return sent.is_string() && AutomationToken::Matches(sent.get_ref<const std::string&>(), token) ? Access::Granted : Access::Refused;
	}

	json DebugAdapter::Refuse(const json& message, const std::string& reason)
	{
		json response = MakeResponse(message.is_object() ? message : json::object());
		response["seq"] = 0;
		response["success"] = false;
		response["message"] = reason;
		// What clients show the user.
		response["body"] = { { "error", { { "id", 1 }, { "format", reason }, { "showUser", true } } } };
		return response;
	}

	void DebugAdapter::SendMessage(json message)
	{
		message["seq"] = m_NextSequence++;
		m_Host.Send(message);
	}

	void DebugAdapter::SendEvent(const char* event, json body)
	{
		SendMessage({ { "type", "event" }, { "event", event }, { "body", std::move(body) } });
	}

	void DebugAdapter::Handle(const json& message)
	{
		// Answers to requests of ours, of which there are none, and things that are not messages.
		if (!IsRequest(message) || m_Done)
			return;
		const std::string command = message["command"].get<std::string>();
		const json none = json::object();
		const auto arguments = message.find("arguments");
		try
		{
			json response = MakeResponse(message);
			response["body"] = Execute(command, arguments != message.end() && arguments->is_object() ? *arguments : none);
			response["success"] = true;
			SendMessage(std::move(response));
		}
		catch (const RequestError& error)
		{
			SendMessage(Refuse(message, error.what()));
			return;
		}
		// What must follow the answer: a client learns first that its request was done, then what came of it.
		if (command == "attach")
			SendEvent("initialized", none);
		else if (command == "continue")
			m_Debugger.Continue();
		else if (command == "next")
			m_Debugger.StepOn(ScriptDebugger::Step::Over);
		else if (command == "stepIn")
			m_Debugger.StepOn(ScriptDebugger::Step::Into);
		else if (command == "stepOut")
			m_Debugger.StepOn(ScriptDebugger::Step::Out);
		else if (command == "disconnect")
			Close();
	}

	void DebugAdapter::RequireStopped() const
	{
		if (!m_Debugger.IsStopped())
			throw RequestError("no script is stopped");
	}

	json DebugAdapter::Execute(const std::string& command, const json& arguments)
	{
		if (command == "initialize")
		{
			m_LineOffset = arguments.value("linesStartAt1", json(true)) == false ? 1 : 0;
			return {
				{ "supportsConfigurationDoneRequest", true },
				{ "supportsConditionalBreakpoints", true },
				{ "supportsHitConditionalBreakpoints", true },
				{ "supportsLogPoints", true },
				{ "supportsBreakpointLocationsRequest", true },
				{ "supportsEvaluateForHovers", true },
				{ "supportsSetVariable", true },
				{ "supportsExceptionInfoRequest", true },
				{ "exceptionBreakpointFilters", json::array({ { { "filter", ErrorFilter }, { "label", "Script errors" }, { "description", "Stop where a script error is raised that no pcall catches." }, { "default", true } } }) },
			};
		}
		if (command == "attach")
		{
			if (m_Debugger.IsAttached() || !m_Debugger.Attach(*this))
				throw RequestError("a debugger is already attached");
			m_Attached = true;
			SV_CORE_INFO("Script debugger: attached");
			return json::object();
		}
		if (command == "disconnect")
			return json::object();
		if (!m_Debugger.IsAttached())
			throw RequestError("attach first");

		if (command == "configurationDone")
			return json::object();
		if (command == "threads")
			return { { "threads", json::array({ { { "id", ScriptThread }, { "name", "Scripts" } } }) } };
		if (command == "setBreakpoints")
			return SetBreakpoints(arguments);
		if (command == "breakpointLocations")
		{
			const int first = RequireInteger(arguments, "line") + m_LineOffset;
			const int last = GetInteger(arguments, "endLine").value_or(first - m_LineOffset) + m_LineOffset;
			std::string error;
			json locations = json::array();
			for (const int line : ScriptDebugger::GetBreakableLines(GetScript(arguments), error))
			{
				if (line >= first && line <= last)
					locations.push_back({ { "line", ToClientLine(line) } });
			}
			return { { "breakpoints", locations } };
		}
		if (command == "setExceptionBreakpoints")
		{
			const json filters = arguments.value("filters", json::array());
			m_Debugger.SetStopOnErrors(filters.is_array() && std::ranges::find(filters, json(ErrorFilter)) != filters.end());
			return json::object();
		}
		if (command == "pause")
		{
			if (!m_Debugger.IsStopped())
				m_Debugger.Pause();
			return json::object();
		}

		if (command == "continue" || command == "next" || command == "stepIn" || command == "stepOut")
		{
			RequireStopped();
			return command == "continue" ? json{ { "allThreadsContinued", true } } : json::object();
		}
		if (command == "stackTrace")
			return GetStackTrace(arguments);
		if (command == "scopes")
		{
			RequireStopped();
			json scopes = json::array();
			for (const ScriptScope& scope : m_Debugger.GetScopes(RequireInteger(arguments, "frameId")))
			{
				json entry = { { "name", scope.Name }, { "variablesReference", scope.Reference }, { "expensive", scope.Name == "Globals" } };
				if (scope.Name == "Locals")
					entry["presentationHint"] = "locals";
				scopes.push_back(std::move(entry));
			}
			return { { "scopes", scopes } };
		}
		if (command == "variables")
			return GetVariables(arguments);
		if (command == "setVariable")
		{
			RequireStopped();
			std::string error;
			const auto variable = m_Debugger.SetVariable(RequireInteger(arguments, "variablesReference"), GetText(arguments, "name"), GetText(arguments, "value"), error);
			if (!variable)
				throw RequestError(error);
			return DescribeVariable(*variable, "value");
		}
		if (command == "evaluate")
		{
			RequireStopped();
			std::string error;
			const auto variable = m_Debugger.Evaluate(GetInteger(arguments, "frameId").value_or(0), GetText(arguments, "expression"), error);
			if (!variable)
				throw RequestError(error);
			return DescribeVariable(*variable, "result");
		}
		if (command == "exceptionInfo")
		{
			RequireStopped();
			if (m_Stop.Reason != ScriptStopReason::Error)
				throw RequestError("the script did not stop at an error");
			return { { "exceptionId", "Script error" }, { "description", m_Stop.Text }, { "breakMode", "unhandled" } };
		}
		throw RequestError("unsupported request '" + command + "'");
	}

	json DebugAdapter::SetBreakpoints(const json& arguments)
	{
		const std::string script = GetScript(arguments);
		std::vector<ScriptBreakpoint> wanted;
		if (const auto list = arguments.find("breakpoints"); list != arguments.end() && list->is_array())
		{
			for (const json& entry : *list)
			{
				if (!entry.is_object())
					throw RequestError("a breakpoint must be an object");
				wanted.push_back({ .Line = RequireInteger(entry, "line") + m_LineOffset, .Condition = GetText(entry, "condition"), .HitCondition = GetText(entry, "hitCondition"), .LogMessage = GetText(entry, "logMessage") });
			}
		}
		json breakpoints = json::array();
		for (const ScriptBreakpointStatus& status : m_Debugger.SetBreakpoints(script, wanted))
		{
			json entry = { { "id", status.Id }, { "verified", status.Verified }, { "line", ToClientLine(status.Line) } };
			if (!status.Message.empty())
				entry["message"] = status.Message;
			breakpoints.push_back(std::move(entry));
		}
		return { { "breakpoints", breakpoints } };
	}

	json DebugAdapter::GetStackTrace(const json& arguments) const
	{
		RequireStopped();
		const std::vector<ScriptStackFrame>& frames = m_Debugger.GetFrames();
		const auto start = std::min(static_cast<size_t>(GetInteger(arguments, "startFrame").value_or(0)), frames.size());
		const auto levels = static_cast<size_t>(GetInteger(arguments, "levels").value_or(0));
		const size_t end = levels == 0 ? frames.size() : std::min(start + levels, frames.size());
		json result = json::array();
		for (size_t i = start; i < end; i++)
		{
			const ScriptStackFrame& frame = frames[i];
			json entry = { { "id", frame.Id }, { "name", frame.Name }, { "line", frame.Script.empty() ? 0 : ToClientLine(frame.Line) }, { "column", frame.Script.empty() ? 0 : 1 - m_LineOffset } };
			if (frame.Script.empty())
				entry["presentationHint"] = "subtle";
			else
				entry["source"] = DescribeSource(frame.Script);
			result.push_back(std::move(entry));
		}
		return { { "stackFrames", result }, { "totalFrames", frames.size() } };
	}

	json DebugAdapter::GetVariables(const json& arguments)
	{
		RequireStopped();
		const auto variables = m_Debugger.GetVariables(RequireInteger(arguments, "variablesReference"));
		if (!variables)
			throw RequestError("no such variables; the script has gone on since");
		json result = json::array();
		for (const ScriptVariable& variable : *variables)
		{
			json entry = DescribeVariable(variable, "value");
			entry["name"] = variable.Name;
			result.push_back(std::move(entry));
		}
		return { { "variables", result } };
	}

	void DebugAdapter::WaitWhileStopped(const ScriptStop& stop)
	{
		m_Stop = stop;
		json body = { { "threadId", ScriptThread }, { "allThreadsStopped", true } };
		switch (stop.Reason)
		{
			case ScriptStopReason::Breakpoint:
				body["reason"] = "breakpoint";
				body["hitBreakpointIds"] = json::array({ stop.BreakpointId });
				break;
			case ScriptStopReason::Step:
				body["reason"] = "step";
				break;
			case ScriptStopReason::Pause:
				body["reason"] = "pause";
				break;
			case ScriptStopReason::Error:
				body["reason"] = "exception";
				body["description"] = "Script error";
				break;
		}
		if (!stop.Text.empty())
			body["text"] = stop.Text;
		if (stop.Reason == ScriptStopReason::Breakpoint && !stop.Text.empty())
			SendEvent("output", { { "category", "important" }, { "output", stop.Text + "\n" } });
		SendEvent("stopped", std::move(body));
		while (m_Debugger.IsStopped())
			m_Host.Serve(true);
	}

	void DebugAdapter::OnInterrupted()
	{
		m_Host.Serve(false);
	}

	void DebugAdapter::OnOutput(const std::string& text, const std::string& script, int line)
	{
		SendEvent("output", { { "category", "console" }, { "output", text + "\n" }, { "source", DescribeSource(script) }, { "line", ToClientLine(line) } });
	}

}
