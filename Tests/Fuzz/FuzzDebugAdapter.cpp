// Bytes of whoever reaches the script debugger's port: the framing, the access check, and the requests of a client that has
// attached, while a script is stopped. `evaluate`, `setVariable` and breakpoint conditions run the client's Lua by design, so
// what they are given is not fuzzed.
#include "FuzzCommon.h"

#include <Suevite/Automation/DebugAdapter.h>
#include <Suevite/Core/JsonUtils.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	SueviteFuzz::Init();
	Suevite::DebugMessageReader reader;
	Suevite::ScriptDebugger debugger;
	Suevite::DebugAdapter adapter(debugger, { [](const nlohmann::json& message) { (void)message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace); }, [](bool) {} });
	adapter.Handle({ { "seq", 1 }, { "type", "request" }, { "command", "attach" } });
	const std::string_view bytes = SueviteFuzz::AsText(data, size);
	std::string error;
	// In two parts, so that a message may be incomplete at first.
	for (const std::string_view part : { bytes.substr(0, size / 2), bytes.substr(size / 2) })
	{
		reader.Append(part);
		while (const auto text = reader.Next(error))
		{
			const auto message = Suevite::ParseJson(*text);
			(void)Suevite::DebugAdapter::CheckAccess(message, "token");
			(void)Suevite::DebugAdapter::Refuse(message, "refused");
			adapter.Handle(message);
		}
	}
	return 0;
}
