#include "Suevite/Automation/DebugAdapterServer.h"

#include "Suevite/Core/CrashReporter.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Core/Log.h"

#include <spdlog/fmt/fmt.h>

#include <chrono>
#include <utility>

namespace Suevite {

	namespace {

		constexpr int PollMilliseconds = 50;
		constexpr int SendTimeoutMilliseconds = 2000;
		// Between two calls of the idle function while a script is stopped.
		constexpr std::chrono::milliseconds IdleInterval{ 10 };

		std::string Frame(const nlohmann::json& message)
		{
			const std::string text = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
			return fmt::format("Content-Length: {}\r\n\r\n{}", text.size(), text);
		}

	}

	bool DebugAdapterServer::Start(uint16_t port, std::string& outError)
	{
		if (IsRunning())
		{
			outError = "the script debugger is already running";
			return false;
		}
		LoopbackSocket listener = LoopbackSocket::Listen(port, outError);
		if (!listener.IsOpen())
			return false;
		// The file belongs to whoever listens on the port, so not earlier; and no client is served before it is there.
		m_Token = AutomationToken::Create();
		if (!m_Token.Publish(listener.GetPort(), outError))
			return false;
		m_Port = listener.GetPort();
		m_Listener = std::move(listener);
		m_Stopping = false;
		m_Thread = std::thread([this]() {
			const CrashReporter::ThreadStack crashStack;
			Run();
		});
		SV_CORE_INFO("Script debugger listening on 127.0.0.1:{}", m_Port);
		return true;
	}

	void DebugAdapterServer::Stop()
	{
		if (!IsRunning())
			return;
		// While the port is still ours: afterwards the file could be another editor's.
		m_Token.Withdraw();
		m_Stopping = true;
		m_Thread.join();
		m_Listener.Close();
		m_Adapter.reset();
		m_Incoming.clear();
	}

	void DebugAdapterServer::Run()
	{
		while (!m_Stopping)
		{
			if (m_Listener.WaitReadable(PollMilliseconds) <= 0)
				continue;
			LoopbackSocket client = m_Listener.Accept(SendTimeoutMilliseconds);
			if (!client.IsOpen())
				continue;
			{
				const std::scoped_lock lock(m_ClientMutex);
				m_Client = std::move(client);
				++m_ClientId;
			}
			Push({ .Type = Incoming::Kind::Connected });
			ServeClient();
			{
				const std::scoped_lock lock(m_ClientMutex);
				m_Client.Close();
			}
			Push({ .Type = Incoming::Kind::Disconnected });
		}
	}

	void DebugAdapterServer::ServeClient()
	{
		DebugMessageReader reader;
		reader.SetMaxMessageBytes(MaxUnknownClientBytes);
		bool attached = false;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(m_AttachTimeoutMilliseconds.load());
		while (!m_Stopping && m_ClosingClient != m_ClientId)
		{
			if (!attached && std::chrono::steady_clock::now() >= deadline)
			{
				SV_CORE_WARN("Script debugger: closing connection; it did not attach in time");
				return;
			}
			const int ready = m_Client.WaitReadable(PollMilliseconds);
			if (ready < 0 || (ready > 0 && !ReceiveMessages(reader, attached)))
				return;
			// Told at once, rather than left waiting for an answer.
			if (ready == 0 && m_Listener.WaitReadable(0) > 0 && m_Listener.Accept(SendTimeoutMilliseconds).IsOpen())
				SV_CORE_WARN("Script debugger: turned a client away; it serves one at a time");
		}
	}

	bool DebugAdapterServer::ReceiveMessages(DebugMessageReader& reader, bool& attached)
	{
		char chunk[4096];
		const int64_t received = m_Client.Receive(chunk, sizeof(chunk));
		if (received <= 0)
			return false;
		reader.Append({ chunk, static_cast<size_t>(received) });
		std::string error;
		while (std::optional<std::string> message = reader.Next(error))
		{
			if (!attached)
			{
				const nlohmann::json parsed = ParseJson(*message);
				switch (DebugAdapter::CheckAccess(parsed, m_Token.GetText()))
				{
					case DebugAdapter::Access::Harmless:
						break;
					case DebugAdapter::Access::Granted:
						attached = true;
						reader.SetMaxMessageBytes(size_t{ 16 } * 1024 * 1024);
						break;
					case DebugAdapter::Access::Refused:
						SV_CORE_WARN("Script debugger: closing connection; it did not send this editor's access token");
						Send(m_ClientId, DebugAdapter::Refuse(parsed, fmt::format("attach with this editor's access token: \"token\" must be the text of SueviteEditor/Automation/{}.token in your user data folder; see Docs/Debugging.md", m_Port)));
						return false;
				}
			}
			Push({ .Text = std::move(*message) });
		}
		if (error.empty())
			return true;
		SV_CORE_WARN("Script debugger: closing connection; {}", error);
		return false;
	}

	void DebugAdapterServer::Push(Incoming incoming)
	{
		incoming.Client = m_ClientId;
		{
			const std::scoped_lock lock(m_IncomingMutex);
			m_Incoming.push_back(std::move(incoming));
		}
		m_IncomingAdded.notify_one();
		// A script may be running, for as long as it likes.
		m_Debugger.Interrupt();
	}

	void DebugAdapterServer::Send(uint64_t client, const nlohmann::json& message)
	{
		const std::scoped_lock lock(m_ClientMutex);
		std::string error;
		if (client != m_ClientId || client == m_ClosingClient || !m_Client.IsOpen() || m_Client.Send(Frame(message), error))
			return;
		SV_CORE_WARN("Script debugger: closing connection; cannot send to it: {}", error);
		m_ClosingClient = client;
	}

	void DebugAdapterServer::Update()
	{
		Serve(false, false);
	}

	void DebugAdapterServer::Serve(bool stopped, bool nested)
	{
		if (stopped)
		{
			if (m_Idle)
				m_Idle();
			std::unique_lock lock(m_IncomingMutex);
			m_IncomingAdded.wait_for(lock, IdleInterval, [this]() { return !m_Incoming.empty(); });
		}
		// Not past the message that lets a script go on: the next ones are for when it has stopped again.
		while (!stopped || m_Debugger.IsStopped())
		{
			Incoming incoming;
			{
				const std::scoped_lock lock(m_IncomingMutex);
				if (m_Incoming.empty())
					return;
				// A new client's adapter replaces this one, which a script on the stack may still be using.
				if (m_Incoming.front().Type == Incoming::Kind::Connected && m_Adapter && nested)
					return;
				incoming = std::move(m_Incoming.front());
				m_Incoming.pop_front();
			}
			Handle(incoming);
		}
	}

	void DebugAdapterServer::Handle(const Incoming& incoming)
	{
		switch (incoming.Type)
		{
			case Incoming::Kind::Connected:
				m_AdapterClient = incoming.Client;
				m_Adapter = CreateScope<DebugAdapter>(m_Debugger, DebugAdapter::Host{ [this](const nlohmann::json& message) { Send(m_AdapterClient, message); }, [this](bool stopped) { Serve(stopped, true); } });
				break;
			case Incoming::Kind::Message:
				if (!m_Adapter)
					break;
				m_Adapter->Handle(ParseJson(incoming.Text));
				if (m_Adapter->IsDone())
					m_ClosingClient = incoming.Client;
				break;
			case Incoming::Kind::Disconnected:
				if (m_Adapter)
				{
					m_Adapter->Close();
				}
				break;
		}
	}

	void DebugAdapterServer::Disconnect()
	{
		if (!m_Adapter)
			return;
		m_Adapter->Close();
		m_ClosingClient = m_AdapterClient;
	}

}
