#include "Suevite/Scripting/LuaInternals.h"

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

	void ForEachLuaThread(lua_State* state, const std::function<void(lua_State*)>& visit)
	{
		global_State* const global = G(state);
		visit(global->mainthread);
		// Threads have no finalizer, so they are all in this list.
		for (GCObject* object = global->allgc; object; object = object->next)
		{
			if (object->tt == LUA_VTHREAD)
				visit(gco2th(object));
		}
	}

	bool SetHooksAllowed(lua_State* thread, bool allowed)
	{
		const bool previous = thread->allowhook != 0;
		thread->allowhook = allowed ? 1 : 0;
		return previous;
	}

}
