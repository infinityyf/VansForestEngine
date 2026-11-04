#pragma once

#include <glm/vec3.hpp>

extern "C"
{
#include <lauxlib.h>
}

namespace VansRuntime::Detail
{
inline glm::vec3 ReadVec3(lua_State* L, int index)
{
	if (lua_istable(L, index))
	{
		index = lua_absindex(L, index);
		lua_getfield(L, index, "x");
		const float x = static_cast<float>(luaL_optnumber(L, -1, 0.0));
		lua_pop(L, 1);
		lua_getfield(L, index, "y");
		const float y = static_cast<float>(luaL_optnumber(L, -1, 0.0));
		lua_pop(L, 1);
		lua_getfield(L, index, "z");
		const float z = static_cast<float>(luaL_optnumber(L, -1, 0.0));
		lua_pop(L, 1);
		return glm::vec3(x, y, z);
	}

	return glm::vec3(
		static_cast<float>(luaL_checknumber(L, index)),
		static_cast<float>(luaL_checknumber(L, index + 1)),
		static_cast<float>(luaL_checknumber(L, index + 2)));
}
}
