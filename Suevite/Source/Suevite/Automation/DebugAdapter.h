#pragma once

#include "Suevite/Scripting/ScriptDebugger.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Suevite {

	// Takes Debug Adapter Protocol messages ("Content-Length: N", a blank line, N bytes) out of a stream of bytes from anyone who
	// can reach the port. Strict on purpose: a web page can make a browser post to it, and an HTTP request has a Content-Length
	// too, so nothing but the protocol's own headers may stand before the message.
	class DebugMessageReader
	{
	public:
		static constexpr size_t MaxHeaderBytes = 256;

		void SetMaxMessageBytes(size_t bytes) { m_MaxMessageBytes = bytes; }
		void Append(std::string_view bytes) { m_Buffer += bytes; }
		// The next whole message; nullopt when there is none yet, or with an error, after which the stream has no meaning.
		std::optional<std::string> Next(std::string& outError);

	private:
		std::string m_Buffer;
		size_t m_MaxMessageBytes = size_t{ 16 } * 1024 * 1024;
	};

	// Speaks the Debug Adapter Protocol (https://microsoft.github.io/debug-adapter-protocol) with one client and drives a
	// ScriptDebugger for it. No transport and no threads: DebugAdapterServer has those. The client attaches to a running editor;
	// it cannot launch one. Scripts all run on one thread, which is the only one it shows.
	class DebugAdapter final : private ScriptDebugger::Listener
	{
	public:
		struct Host
		{
			std::function<void(const nlohmann::json& message)> Send;
			// Hands over the messages that have come, through Handle. While stopped it is called over and over, and may wait a
			// moment for one.
			std::function<void(bool stopped)> Serve;
		};

		DebugAdapter(ScriptDebugger& debugger, Host host);
		~DebugAdapter();

		DebugAdapter(const DebugAdapter&) = delete;
		DebugAdapter& operator=(const DebugAdapter&) = delete;

		void Handle(const nlohmann::json& message);
		// The client is gone: lets go of the scripts. A stopped script's call to this object is still running then, so it must live
		// until that returns.
		void Close();
		// The client said goodbye.
		bool IsDone() const { return m_Done; }

		enum class Access
		{
			// Says nothing about scripts, so anyone may ask.
			Harmless,
			Granted,
			Refused
		};
		// What a client that has not shown the token yet may do: `attach` carries it, as "token" in its arguments.
		static Access CheckAccess(const nlohmann::json& message, std::string_view token);
		// The answer to a refused request.
		static nlohmann::json Refuse(const nlohmann::json& message, const std::string& reason);

	private:
		void WaitWhileStopped(const ScriptStop& stop) override;
		void OnInterrupted() override;
		void OnOutput(const std::string& text, const std::string& script, int line) override;

		// Returns the response's body; throws RequestError.
		nlohmann::json Execute(const std::string& command, const nlohmann::json& arguments);
		nlohmann::json SetBreakpoints(const nlohmann::json& arguments);
		nlohmann::json GetStackTrace(const nlohmann::json& arguments) const;
		nlohmann::json GetVariables(const nlohmann::json& arguments);
		void RequireStopped() const;
		void SendMessage(nlohmann::json message);
		void SendEvent(const char* event, nlohmann::json body);
		// The client's lines may count from 0; Lua's count from 1.
		int ToClientLine(int line) const { return line - m_LineOffset; }

		ScriptDebugger& m_Debugger;
		Host m_Host;
		int m_NextSequence = 1;
		int m_LineOffset = 0;
		bool m_Attached = false;
		bool m_Done = false;
		ScriptStop m_Stop;
	};

}
