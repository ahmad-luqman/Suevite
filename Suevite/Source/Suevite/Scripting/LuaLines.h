#pragma once

#include <set>

struct lua_State;

namespace Suevite {

	// The lines of the Lua function on top of the stack, and of every function written inside it, at which a line hook fires.
	// lua_getinfo tells only those of functions that exist, so this one reads Lua's own structures: the only file that does.
	std::set<int> CollectLuaLines(lua_State* state);

}
