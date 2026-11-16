#pragma once

struct lua_State;

namespace VansRuntime
{
class VansLuaCrowdBridge final
{
public:
    static void Register(lua_State* state);
};
}
