#pragma once

#include <functional>
#include <set>

struct lua_State;

namespace Suevite {

	// What the script debugger needs of Lua that its API does not offer. The only file that reads Lua's own structures.

	// The lines of the Lua function on top of the stack, and of every function written inside it, at which a line hook fires.
	// lua_getinfo tells only those of functions that exist.
	std::set<int> CollectLuaLines(lua_State* state);

	// Every thread of the state, the main one and coroutines that nothing but a script knows. `visit` must not run Lua or
	// allocate in it.
	void ForEachLuaThread(lua_State* state, const std::function<void(lua_State*)>& visit);

	// Whether hooks run in the thread, which Lua turns off inside a hook. Returns what it was.
	bool SetHooksAllowed(lua_State* thread, bool allowed);

}
