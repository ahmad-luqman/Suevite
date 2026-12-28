#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Suevite {

	// What a host gives a client so that it can come back as the same peer (NetWelcome, NetHello): 128 random bits, which
	// whoever holds them can use, so they are never logged. Sessions are not encrypted, so someone who reads the traffic can
	// read them too.
	struct NetToken
	{
		uint64_t High = 0;
		uint64_t Low = 0;

		// All zero: no token.
		bool IsValid() const { return High != 0 || Low != 0; }
		bool operator==(const NetToken&) const = default;

		// A new one from the operating system's generator; not valid (logged) when it has no random numbers to give.
		static NetToken Create();
		// 32 hexadecimal digits (Lua Network.GetReconnectToken), and back: nullopt for anything else, all zeros included.
		std::string ToText() const;
		static std::optional<NetToken> FromText(std::string_view text);
	};

}
