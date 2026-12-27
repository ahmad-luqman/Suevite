#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Suevite {

	// A TCP socket bound to 127.0.0.1, which other machines cannot reach: what the editor's servers listen on and talk through.
	// One thread may receive while another sends; closing waits for neither, so stop using it first.
	class LoopbackSocket
	{
	public:
		LoopbackSocket() = default;
		~LoopbackSocket() { Close(); }
		LoopbackSocket(LoopbackSocket&& other) noexcept;
		LoopbackSocket& operator=(LoopbackSocket&& other) noexcept;
		LoopbackSocket(const LoopbackSocket&) = delete;
		LoopbackSocket& operator=(const LoopbackSocket&) = delete;

		// Port 0 picks a free one. No other process can take the port while this listens.
		static LoopbackSocket Listen(uint16_t port, std::string& outError);
		// The next client of a listening socket; closed when there is none. A client that takes no data for the timeout fails Send,
		// so one that stopped reading cannot block its server.
		LoopbackSocket Accept(int sendTimeoutMilliseconds) const;

		bool IsOpen() const { return m_Socket != Invalid; }
		// Of a listening socket.
		uint16_t GetPort() const { return m_Port; }
		// Above 0: there is data, a client or an end to receive; 0: nothing in that time; below 0: failed.
		int WaitReadable(int timeoutMilliseconds) const;
		// Bytes received; 0 or less when the connection ended.
		int64_t Receive(char* buffer, size_t size) const;
		// False when the other side did not take all of it.
		bool Send(std::string_view data, std::string& outError) const;
		void Close();

	private:
		static constexpr intptr_t Invalid = -1;

		intptr_t m_Socket = Invalid;
		uint16_t m_Port = 0;
	};

}
