#pragma once

#include <string>
#include <string_view>

struct lua_State;

namespace Suevite {

	// The text of script errors: "<message> (<context>)", then, on lines of its own, one "stack traceback:" as Lua writes it. An
	// error can pass through several protected calls before it is reported (a module's through require, a coroutine's through
	// StartCoroutine), each knowing part of this, so the text is put together as it travels.
	namespace ScriptErrorText {

		// The message handler of every protected call into scripts: the error object as text, with the call stack. An error that
		// brings its traceback along keeps it, as that one is from where it was raised.
		int HandleMessage(lua_State* state);

		// The value on top of the stack as text (popped): never raises, and runs a __tostring protected.
		std::string PopAsText(lua_State* state);
		// The call stack of `thread` from `level` up, in the form HandleMessage appends; empty if it cannot be told.
		// Level 0 of `running` itself is the function that looks.
		std::string GetTraceback(lua_State* running, lua_State* thread, int level = 0);

		// Adds what was running (" (in OnUpdate)") to the message, before any traceback.
		std::string AddContext(std::string error, std::string_view context);
		// Continues the error's traceback with the frames of another, under a line saying how they relate.
		std::string ContinueTraceback(std::string error, std::string_view relation, std::string_view traceback);
		bool HasTraceback(std::string_view error);

		struct Parts
		{
			std::string_view Message;
			// From "stack traceback:" on; empty without one.
			std::string_view Traceback;
		};
		// Views into `error`.
		Parts Split(std::string_view error);

	}

}
