#include "Suevite/Automation/AutomationServer.h"

#include "Suevite/Automation/AutomationLimits.h"
#include "Suevite/Automation/AutomationToken.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Core/CrashReporter.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Core/Log.h"

#include <algorithm>
#include <chrono>
#include <string_view>

namespace Suevite {

	namespace {

		// A frame without what the JSON parser skips before a value: white space, and the byte order mark some Windows tools write.
		std::string_view SkipToFrameStart(std::string_view frame)
		{
			constexpr std::string_view ByteOrderMark = "\xEF\xBB\xBF";
			if (frame.starts_with(ByteOrderMark))
				frame.remove_prefix(ByteOrderMark.size());
			frame.remove_prefix(std::min(frame.find_first_not_of(" \t\r"), frame.size()));
			return frame;
		}

		// The start of a refused frame for the log: it came from anyone, so only plain text, and not much of it.
		std::string DescribeRefusedFrame(std::string_view frame)
		{
			constexpr size_t MaxLength = 40;
			std::string text(frame.substr(0, MaxLength));
			std::ranges::replace_if(text, [](char character) { return character < ' ' || character > '~'; }, '?');
			return text;
		}

	}

	AutomationServer::~AutomationServer()
	{
		Stop();
	}

	bool AutomationServer::Start(uint16_t port, RequestHandler handler, std::string& outError)
	{
		return StartWithFactory(port, [handler = std::move(handler)]() { return ClientHandler{ handler, nullptr }; }, outError);
	}

	bool AutomationServer::StartWithFactory(uint16_t port, HandlerFactory factory, std::string& outError)
	{
		if (m_Running)
		{
			outError = "server already running";
			return false;
		}

		LoopbackSocket listener = LoopbackSocket::Listen(port, outError);
		if (!listener.IsOpen())
			return false;
		// Not before it listens: Linux lets two sockets with SO_REUSEADDR bind the same port, and only one of them listen, so
		// until then this could replace the token of the editor that gets the port. Clients can connect already, but
		// nobody serves them yet.
		if (std::string error; m_PublishToken && !m_PublishToken(listener.GetPort(), error))
		{
			outError = "cannot publish its access token: " + error;
			return false;
		}
		m_Port = listener.GetPort();
		m_Listener = std::move(listener);
		m_Factory = std::move(factory);
		m_Stopping = false;
		m_Running = true;
		m_Thread = std::thread([this]() {
			const CrashReporter::ThreadStack crashStack;
			Run();
		});
		SV_CORE_INFO("Automation server listening on 127.0.0.1:{}", m_Port);
		return true;
	}

	void AutomationServer::SetAccessToken(std::string token, PublishToken publish)
	{
		SV_CORE_ASSERT(!m_Running, "the access token is set before the server starts");
		SV_CORE_ASSERT(!token.empty(), "an empty access token would let everyone in");
		m_AccessToken = std::move(token);
		m_PublishToken = std::move(publish);
	}

	bool AutomationServer::IsAccessToken(const std::string& line) const
	{
		const nlohmann::json frame = ParseJson(line);
		if (!frame.is_object() || !frame.contains("auth") || !frame["auth"].is_string())
			return false;
		return AutomationToken::Matches(frame["auth"].get_ref<const std::string&>(), m_AccessToken);
	}

	void AutomationServer::Stop()
	{
		if (!m_Running)
			return;
		m_Stopping = true;
		if (m_Thread.joinable())
			m_Thread.join();
		m_Listener.Close();
		m_Running = false;
	}

	void AutomationServer::Run()
	{
		while (!m_Stopping)
		{
			if (m_Listener.WaitReadable(IdlePollMilliseconds) <= 0)
				continue;
			// Event streams send data the client did not ask for; one that stops reading must not block us forever.
			const LoopbackSocket client = m_Listener.Accept(m_SendTimeoutMilliseconds);
			if (client.IsOpen())
				ServeClient(client, m_Factory());
		}
	}

	void AutomationServer::ServeClient(const LoopbackSocket& client, const ClientHandler& handler)
	{
		std::string buffer;
		char chunk[4096];
		// Until a frame that is not blank arrives.
		bool awaitingFirstFrame = true;
		bool authenticated = m_AccessToken.empty();
		const auto authDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(m_AuthTimeoutMilliseconds.load());
		SV_CORE_ASSERT(handler.OnRequest, "a client handler needs OnRequest");
		const auto send = [&](const std::string& data, const char* what) {
			std::string error;
			if (client.Send(data, error))
				return true;
			SV_CORE_WARN("Automation: closing connection; cannot send {} bytes of {}: {}", data.size(), what, error);
			return false;
		};
		const auto sendPending = [&]() {
			if (!handler.TakePending)
				return true;
			const std::string frames = handler.TakePending();
			return frames.empty() || send(frames, "event frames");
		};

		while (!m_Stopping)
		{
			const int ready = client.WaitReadable(IdlePollMilliseconds);
			if (ready < 0)
				return;
			if (!authenticated && std::chrono::steady_clock::now() >= authDeadline)
			{
				SV_CORE_WARN("Automation: closing connection; it did not send the access token in time");
				return;
			}
			if (ready == 0)
			{
				if (!authenticated)
					continue;
				if (!sendPending())
					return;
				continue;
			}

			const int64_t received = client.Receive(chunk, sizeof(chunk));
			if (received <= 0)
				return; // closed or error
			buffer.append(chunk, static_cast<size_t>(received));

			size_t newline;
			while ((newline = buffer.find('\n')) != std::string::npos)
			{
				if (newline > MaxAutomationLineBytes)
				{
					SV_CORE_WARN("Automation: closing connection; frame size {} exceeds {} byte limit", newline, MaxAutomationLineBytes);
					return;
				}
				std::string line = buffer.substr(0, newline);
				buffer.erase(0, newline + 1);
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (const std::string_view frame = SkipToFrameStart(line); awaitingFirstFrame && !frame.empty())
				{
					awaitingFirstFrame = false;
					// A web page can reach this port: a browser sends a cross-origin POST without a preflight, unless it blocks
					// local network access. The page chooses the body of its request but not the request line, which fails
					// here, so nothing behind that line reaches a handler. Every automation client opens with an object or an
					// array, or malformed JSON that starts like one.
					if (frame.front() != '{' && frame.front() != '[')
					{
						SV_CORE_WARN("Automation: closing connection; its first frame does not open a JSON object or array (an HTTP request from a web page looks like this): '{}'", m_AccessToken.empty() ? DescribeRefusedFrame(frame) : "not shown, as it could hold the access token");
						const std::string refusal = R"({"ok":false,"error":"this port speaks newline-delimited JSON"})";
						send(refusal + "\n", "a refusal");
						return;
					}
				}
				if (!authenticated)
				{
					if (SkipToFrameStart(line).empty())
						continue;
					if (!IsAccessToken(line))
					{
						SV_CORE_WARN("Automation: closing connection; its first frame does not hold this editor's access token");
						const std::string refusal = R"({"ok":false,"error":"send this editor's access token first: {\"auth\": \"<token>\"}, with the text of SueviteEditor/Automation/<port>.token in your user data folder, or connect through scripts/mcp_editor.py; see Docs/MCP.md"})";
						send(refusal + "\n", "a refusal");
						return;
					}
					authenticated = true;
					if (!send("{\"ok\":true}\n", "a response"))
						return;
					continue;
				}
				const std::string response = handler.OnRequest(line);
				if (!response.empty() && !send(response + "\n", "a response"))
					return;
				if (!sendPending())
					return;
			}
			if (!authenticated && buffer.size() > MaxAuthBytes)
			{
				SV_CORE_WARN("Automation: closing connection; it sent {} bytes without the access token", buffer.size());
				return;
			}
			if (buffer.size() > MaxAutomationLineBytes)
			{
				SV_CORE_WARN("Automation: closing connection; frame size {} exceeds {} byte limit", buffer.size(), MaxAutomationLineBytes);
				return;
			}
		}
	}

}
