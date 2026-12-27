#include "Suevite/Automation/LoopbackSocket.h"

#include "Suevite/Core/Base.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/Log.h"

#if defined(SV_PLATFORM_WINDOWS)
	#include <winsock2.h>
	#include <ws2tcpip.h>
using SocketHandle = SOCKET;
static const SocketHandle s_InvalidSocket = INVALID_SOCKET;
#else
	#include <arpa/inet.h>
	#include <netinet/in.h>
	#include <sys/select.h>
	#include <sys/socket.h>
	#include <unistd.h>
using SocketHandle = int;
static const SocketHandle s_InvalidSocket = -1;
#endif

#include <cerrno>
#include <cstring>
#include <system_error>
#include <utility>

namespace Suevite {

	namespace {

		SocketHandle ToSocket(intptr_t value)
		{
			return static_cast<SocketHandle>(value);
		}

		void CloseHandle(SocketHandle socket)
		{
#if defined(SV_PLATFORM_WINDOWS)
			closesocket(socket);
			// Winsock counts its users: every open socket here is one.
			WSACleanup();
#else
			close(socket);
#endif
		}

		// The reason the last socket call failed.
		std::string LastSocketError()
		{
#if defined(SV_PLATFORM_WINDOWS)
			const int code = WSAGetLastError();
			if (code == WSAETIMEDOUT || code == WSAEWOULDBLOCK)
				return "timed out (the client stopped reading)";
			return FileSystem::DescribeError(std::error_code(code, std::system_category()));
#else
			const int code = errno;
			if (code == EAGAIN || code == EWOULDBLOCK)
				return "timed out (the client stopped reading)";
			return std::generic_category().message(code);
#endif
		}

		bool StartSockets()
		{
#if defined(SV_PLATFORM_WINDOWS)
			WSADATA data;
			return WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
			return true;
#endif
		}

	}

	LoopbackSocket::LoopbackSocket(LoopbackSocket&& other) noexcept
		: m_Socket(std::exchange(other.m_Socket, Invalid))
		, m_Port(other.m_Port)
	{
	}

	LoopbackSocket& LoopbackSocket::operator=(LoopbackSocket&& other) noexcept
	{
		if (this != &other)
		{
			Close();
			m_Socket = std::exchange(other.m_Socket, Invalid);
			m_Port = other.m_Port;
		}
		return *this;
	}

	void LoopbackSocket::Close()
	{
		if (IsOpen())
			CloseHandle(ToSocket(std::exchange(m_Socket, Invalid)));
	}

	LoopbackSocket LoopbackSocket::Listen(uint16_t port, std::string& outError)
	{
		LoopbackSocket result;
		if (!StartSockets())
		{
			outError = "WSAStartup failed";
			return result;
		}
		const SocketHandle listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (listener == s_InvalidSocket)
		{
#if defined(SV_PLATFORM_WINDOWS)
			WSACleanup();
#endif
			outError = "cannot create socket";
			return result;
		}
		result.m_Socket = static_cast<intptr_t>(listener);

		int enabled = 1;
#if defined(SV_PLATFORM_WINDOWS)
		// On Windows SO_REUSEADDR would let another process bind (hijack) the same port; demand exclusivity.
		setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&enabled), sizeof(enabled));
#else
		// Allows restarting the editor immediately while old connections linger in TIME_WAIT.
		setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
#endif

		sockaddr_in address;
		std::memset(&address, 0, sizeof(address));
		address.sin_family = AF_INET;
		address.sin_port = htons(port);
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // never reachable from other machines
		if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener, 4) != 0)
		{
			outError = "cannot listen on 127.0.0.1:" + std::to_string(port) + " (port in use?)";
			result.Close();
			return result;
		}
		socklen_t length = sizeof(address);
		getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
		result.m_Port = ntohs(address.sin_port);
		return result;
	}

	LoopbackSocket LoopbackSocket::Accept(int sendTimeoutMilliseconds) const
	{
		LoopbackSocket result;
		if (!StartSockets())
			return result;
		const SocketHandle client = accept(ToSocket(m_Socket), nullptr, nullptr);
		if (client == s_InvalidSocket)
		{
#if defined(SV_PLATFORM_WINDOWS)
			WSACleanup();
#endif
			return result;
		}
		result.m_Socket = static_cast<intptr_t>(client);
#if defined(SV_PLATFORM_MACOS)
		int noSigPipe = 1;
		setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
#endif
#if defined(SV_PLATFORM_WINDOWS)
		const DWORD timeout = static_cast<DWORD>(sendTimeoutMilliseconds);
		const int timeoutSet = setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
		timeval timeout;
		timeout.tv_sec = sendTimeoutMilliseconds / 1000;
		timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(sendTimeoutMilliseconds % 1000) * 1000;
		const int timeoutSet = setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
		if (timeoutSet != 0)
			SV_CORE_WARN("Automation: cannot set a send timeout ({}); a client that stops reading can stall the server", LastSocketError());
		return result;
	}

	int LoopbackSocket::WaitReadable(int timeoutMilliseconds) const
	{
		const SocketHandle socket = ToSocket(m_Socket);
		fd_set set;
		FD_ZERO(&set);
		FD_SET(socket, &set);
		timeval timeout;
		timeout.tv_sec = timeoutMilliseconds / 1000;
		timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(timeoutMilliseconds % 1000) * 1000;
		return select(static_cast<int>(socket) + 1, &set, nullptr, nullptr, &timeout);
	}

	int64_t LoopbackSocket::Receive(char* buffer, size_t size) const
	{
#if defined(SV_PLATFORM_WINDOWS)
		return recv(ToSocket(m_Socket), buffer, static_cast<int>(size), 0);
#else
		return recv(ToSocket(m_Socket), buffer, size, 0);
#endif
	}

	bool LoopbackSocket::Send(std::string_view data, std::string& outError) const
	{
		while (!data.empty())
		{
#if defined(SV_PLATFORM_WINDOWS)
			const int result = send(ToSocket(m_Socket), data.data(), static_cast<int>(data.size()), 0);
#elif defined(SV_PLATFORM_LINUX)
			const ssize_t result = send(ToSocket(m_Socket), data.data(), data.size(), MSG_NOSIGNAL);
#else
			const ssize_t result = send(ToSocket(m_Socket), data.data(), data.size(), 0);
#endif
			if (result <= 0)
			{
				outError = result == 0 ? std::string("connection closed") : LastSocketError();
				return false;
			}
			data.remove_prefix(static_cast<size_t>(result));
		}
		return true;
	}

}
