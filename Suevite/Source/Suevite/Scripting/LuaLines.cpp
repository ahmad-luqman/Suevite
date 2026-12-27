#include "Suevite/Scripting/LuaLines.h"

extern "C" {
#include <lua.h>

#include <lobject.h>
#include <lstate.h>

#include <ldebug.h>
}

namespace Suevite {

	namespace {

		void AddLines(const Proto& function, std::set<int>& lines)
		{
			// As collectvalidlines (ldebug.c): the instruction that prepares variable arguments has no line of its own.
			for (int instruction = function.is_vararg ? 1 : 0; instruction < function.sizelineinfo; instruction++)
				lines.insert(luaG_getfuncline(&function, instruction));
			for (int i = 0; i < function.sizep; i++)
				AddLines(*function.p[i], lines);
		}

	}

	std::set<int> CollectLuaLines(lua_State* state)
	{
		std::set<int> lines;
		if (lua_isfunction(state, -1) && !lua_iscfunction(state, -1))
			AddLines(*static_cast<const LClosure*>(lua_topointer(state, -1))->p, lines);
		return lines;
	}

}
