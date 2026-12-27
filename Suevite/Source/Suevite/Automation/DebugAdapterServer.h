#pragma once

#include "Suevite/Automation/AutomationToken.h"
#include "Suevite/Automation/DebugAdapter.h"
#include "Suevite/Automation/LoopbackSocket.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace Suevite {

	// The editor's script debugger for DAP clients (VS Code, scripts/dap_editor.py), on 127.0.0.1. It serves one client at a time
	// and turns others away. A client sends the access token in its `attach` request (AutomationToken, in the file for this port);
	// before that nothing but `initialize` is answered.
	//
	// A thread receives; the requests are handled on the main thread, in Update and, while a script is stopped or busy, from
	// inside it.
	class DebugAdapterServer
	{
	public:
		static constexpr uint16_t DefaultPort = 7421;
		static constexpr int DefaultAttachTimeoutMilliseconds = 10000;
		// Of a client that has not attached.
		static constexpr size_t MaxUnknownClientBytes = size_t{ 64 } * 1024;

		DebugAdapterServer() = default;
		~DebugAdapterServer() { Stop(); }

		DebugAdapterServer(const DebugAdapterServer&) = delete;
		DebugAdapterServer& operator=(const DebugAdapterServer&) = delete;

		// Port 0 picks a free one.
		bool Start(uint16_t port, std::string& outError);
		// Never while a script is stopped.
		void Stop();
		// Every frame.
		void Update();

		// Runs over and over while a script is stopped, as the main thread does nothing else then.
		void SetIdle(std::function<void()> idle) { m_Idle = std::move(idle); }
		// Lets a stopped script go on, and the client go.
		void Disconnect();
		// Tests shorten it.
		void SetAttachTimeout(int milliseconds) { m_AttachTimeoutMilliseconds = milliseconds; }

		bool IsRunning() const { return m_Thread.joinable(); }
		uint16_t GetPort() const { return m_Port; }
		bool IsAttached() const { return m_Debugger.IsAttached(); }
		// Any thread.
		bool IsStopped() const { return m_Debugger.IsStopped(); }

	private:
		struct Incoming
		{
			enum class Kind : uint8_t
			{
				Connected,
				Message,
				Disconnected
			};
			Kind Type = Kind::Message;
			uint64_t Client = 0;
			std::string Text;
		};

		void Run();
		void ServeClient();
		// False when the connection must end.
		bool ReceiveMessages(DebugMessageReader& reader, bool& attached);
		void Push(Incoming incoming);
		void Handle(const Incoming& incoming);
		// `nested`: called by the adapter, which must then survive it.
		void Serve(bool stopped, bool nested);
		// Nothing when that client is no longer the one served: another's answers are not the next one's.
		void Send(uint64_t client, const nlohmann::json& message);

		AutomationToken m_Token;
		LoopbackSocket m_Listener;
		uint16_t m_Port = 0;
		std::thread m_Thread;
		std::atomic<bool> m_Stopping = false;
		std::atomic<int> m_AttachTimeoutMilliseconds = DefaultAttachTimeoutMilliseconds;
		std::function<void()> m_Idle;

		// Of the client served now: replaced by the server thread, sent to by both.
		std::mutex m_ClientMutex;
		LoopbackSocket m_Client;
		std::atomic<uint64_t> m_ClientId = 0;
		// The client the server thread should let go.
		std::atomic<uint64_t> m_ClosingClient = 0;

		std::mutex m_IncomingMutex;
		std::condition_variable m_IncomingAdded;
		std::deque<Incoming> m_Incoming;

		// Main thread.
		ScriptDebugger m_Debugger;
		Scope<DebugAdapter> m_Adapter;
		uint64_t m_AdapterClient = 0;
	};

}
