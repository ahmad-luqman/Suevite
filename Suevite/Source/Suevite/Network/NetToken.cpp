#include "Suevite/Network/NetToken.h"

#include "Suevite/Core/Log.h"

#include <spdlog/fmt/fmt.h>

#include <charconv>
#include <exception>
#include <random>

namespace Suevite {

	NetToken NetToken::Create()
	{
		try
		{
			// The operating system's cryptographic generator with every standard library Suevite builds with.
			std::random_device random;
			const auto next = [&random] {
				const uint64_t high = static_cast<uint32_t>(random());
				return (high << 32) | static_cast<uint32_t>(random());
			};
			NetToken token;
			while (!token.IsValid())
			{
				token.High = next();
				token.Low = next();
			}
			return token;
		}
		catch (const std::exception& e)
		{
			SV_CORE_ERROR("Network: no random numbers for a reconnect token: {}", e.what());
			return {};
		}
	}

	std::string NetToken::ToText() const
	{
		return fmt::format("{:016x}{:016x}", High, Low);
	}

	std::optional<NetToken> NetToken::FromText(std::string_view text)
	{
		constexpr size_t Half = 16;
		if (text.size() != 2 * Half)
			return std::nullopt;
		const auto read = [](std::string_view digits, uint64_t& value) {
			const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
			return error == std::errc() && end == digits.data() + digits.size();
		};
		NetToken token;
		if (!read(text.substr(0, Half), token.High) || !read(text.substr(Half), token.Low) || !token.IsValid())
			return std::nullopt;
		return token;
	}

}
