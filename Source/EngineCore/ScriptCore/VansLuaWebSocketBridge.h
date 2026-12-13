#pragma once
struct lua_State;
namespace Vans { class VansPluginHost; }

namespace VansRuntime::VansLuaWebSocketBridge
{
    bool Bind(lua_State* state, const Vans::VansPluginHost& host);
    void Unbind(lua_State* state);
}
