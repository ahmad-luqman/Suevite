#include "Suevite/Scripting/ScriptErrorText.h"

#include "Suevite/Scripting/ScriptDebugger.h"

#include <sol/sol.hpp>

#include <algorithm>
#include <cstring>

namespace Suevite::ScriptErrorText {

	namespace {

		// luaL_traceback's first line, after the message's newline.
		constexpr const char* TracebackStart = "\nstack traceback:\n";

		int ToText(lua_State* state)
		{
			luaL_tolstring(state, 1, nullptr);
			return 1;
		}

		int PushTraceback(lua_State* state)
		{
			luaL_traceback(state, static_cast<lua_State*>(lua_touserdata(state, 1)), nullptr, static_cast<int>(lua_tointeger(state, 2)));
			return 1;
		}

		// Replaces the value on top with its text. Holds no C++ object: Lua's memory errors longjmp out of it.
		void ConvertToText(lua_State* state)
		{
			if (lua_type(state, -1) == LUA_TSTRING)
				return;
			const int value = lua_gettop(state);
			const char* type = luaL_typename(state, value);
			// An address says nothing, and differs from run to run.
			const bool described = lua_type(state, value) != LUA_TTABLE && lua_type(state, value) != LUA_TUSERDATA;
			if (!described && luaL_getmetafield(state, value, "__tostring") == LUA_TNIL)
			{
				lua_pushfstring(state, "(error object is a %s value)", type);
			}
			else
			{
				lua_settop(state, value);
				lua_pushcfunction(state, &ToText);
				lua_pushvalue(state, value);
				if (lua_pcall(state, 1, 1, 0) != LUA_OK)
					lua_pushfstring(state, "(error object is a %s value whose __tostring failed)", type);
			}
			lua_replace(state, value);
			lua_settop(state, value);
		}

		int ConvertProtected(lua_State* state)
		{
			ConvertToText(state);
			return 1;
		}

	}

	int HandleMessage(lua_State* state)
	{
		lua_settop(state, 1);
		ConvertToText(state);
		const char* message = lua_tostring(state, 1);
		if (!std::strstr(message, TracebackStart))
		{
			ScriptDebugger::OnError(state, 1, message);
			luaL_traceback(state, state, message, 1);
		}
		return 1;
	}

	std::string PopAsText(lua_State* state)
	{
		lua_pushcfunction(state, &ConvertProtected);
		lua_insert(state, -2);
		const int status = lua_pcall(state, 1, 1, 0);
		// Not lua_tostring's conversion of a number, which is what ToText already did.
		const char* text = lua_type(state, -1) == LUA_TSTRING ? lua_tostring(state, -1) : nullptr;
		std::string result = text ? text : status == LUA_OK ? "?"
															: "(the error object cannot be read)";
		lua_pop(state, 1);
		return result;
	}

	std::string GetTraceback(lua_State* running, lua_State* thread, int level)
	{
		lua_pushcfunction(running, &PushTraceback);
		lua_pushlightuserdata(running, thread);
		lua_pushinteger(running, level);
		std::string traceback;
		if (lua_pcall(running, 2, 1, 0) == LUA_OK)
			traceback = lua_tostring(running, -1);
		lua_pop(running, 1);
		return traceback;
	}

	bool HasTraceback(std::string_view error)
	{
		return error.find(TracebackStart) != std::string_view::npos;
	}

	std::string AddContext(std::string error, std::string_view context)
	{
		error.insert(std::min(error.find(TracebackStart), error.size()), context);
		return error;
	}

	std::string ContinueTraceback(std::string error, std::string_view relation, std::string_view traceback)
	{
		const size_t frames = traceback.find('\n');
		if (frames == std::string_view::npos)
			return error;
		if (!HasTraceback(error))
			return error.append("\n").append(traceback);
		error.append("\n\t(").append(relation).append(")").append(traceback.substr(frames));
		return error;
	}

	Parts Split(std::string_view error)
	{
		const size_t start = error.find(TracebackStart);
		if (start == std::string_view::npos)
			return { error, {} };
		return { error.substr(0, start), error.substr(start + 1) };
	}

}
