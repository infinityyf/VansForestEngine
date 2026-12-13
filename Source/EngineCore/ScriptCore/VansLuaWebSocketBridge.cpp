#include "VansLuaWebSocketBridge.h"
#include "../PluginCore/VansPluginHost.h"
#include "../../Plugins/WebSocket/ForestWebSocket.h"
#include <cstring>
#include <new>
extern "C" {
#include <lauxlib.h>
}

namespace VansRuntime::VansLuaWebSocketBridge
{
    namespace
    {
        constexpr char SocketMeta[] = "forest.websocket.connection";
        char bindingKey;

        // The module closure and each socket keep this userdata alive. On
        // unbind invalidate it before the DLL unloads, including saved closures.
        struct Binding { void* instance; const ForestWebSocketV1* api; };
        struct Socket { uint64_t id; Binding* binding; };

        int Fail(lua_State* L, uint32_t result)
        {
            const char* message = "transport_failed";
            switch (result)
            {
            case FOREST_WS_INVALID: message = "invalid_argument"; break;
            case FOREST_WS_NOT_OPEN: message = "not_open"; break;
            case FOREST_WS_LIMIT: message = "limit_exceeded"; break;
            case FOREST_WS_BUSY: message = "queue_full"; break;
            }
            lua_pushnil(L);
            lua_pushstring(L, message);
            return 2;
        }

        Socket& Check(lua_State* L)
        {
            return *static_cast<Socket*>(luaL_checkudata(L, 1, SocketMeta));
        }

        int Connect(lua_State* L)
        {
            auto* binding = static_cast<Binding*>(lua_touserdata(L, lua_upvalueindex(1)));
            if (!binding->api) return Fail(L, FOREST_WS_NOT_OPEN);
            size_t length = 0;
            const char* url = luaL_checklstring(L, 1, &length);
            if (std::strlen(url) != length) return Fail(L, FOREST_WS_INVALID);
            auto* socket = new (lua_newuserdatauv(L, sizeof(Socket), 1)) Socket{0, binding};
            luaL_setmetatable(L, SocketMeta);
            lua_pushvalue(L, lua_upvalueindex(1));
            lua_setiuservalue(L, -2, 1);
            const auto result = binding->api->connect(binding->instance, url, &socket->id);
            if (result != FOREST_WS_OK) return Fail(L, result);
            return 1;
        }

        int Send(lua_State* L)
        {
            auto& socket = Check(L);
            const auto& binding = *socket.binding;
            if (!binding.api || !socket.id) return Fail(L, FOREST_WS_NOT_OPEN);
            size_t length = 0;
            const char* data = luaL_checklstring(L, 2, &length);
            if (length > FOREST_WS_MAX_MESSAGE) return Fail(L, FOREST_WS_LIMIT);
            if (!lua_isnoneornil(L, 3)) luaL_checktype(L, 3, LUA_TBOOLEAN);
            const auto result = binding.api->send(binding.instance, socket.id, data,
                static_cast<uint32_t>(length), lua_toboolean(L, 3));
            if (result != FOREST_WS_OK) return Fail(L, result);
            lua_pushboolean(L, 1);
            return 1;
        }

        int Close(lua_State* L)
        {
            auto& socket = Check(L);
            const auto& binding = *socket.binding;
            if (binding.api && socket.id) binding.api->close(binding.instance, socket.id);
            socket.id = 0;
            return 0;
        }

        int Poll(lua_State* L)
        {
            auto& socket = Check(L);
            const auto& binding = *socket.binding;
            if (!binding.api || !socket.id) return Fail(L, FOREST_WS_NOT_OPEN);
            ForestWsEvent event{};
            const auto result = binding.api->poll(binding.instance, socket.id, &event);
            if (result == FOREST_WS_EMPTY) { lua_pushnil(L); return 1; }
            if (result != FOREST_WS_OK) return Fail(L, result);
            static constexpr const char* types[]{"open", "text", "binary", "closed", "error"};
            if (event.type > FOREST_WS_ERROR) return Fail(L, FOREST_WS_FAILED);
            lua_createtable(L, 0, 3);
            lua_pushstring(L, types[event.type]);
            lua_setfield(L, -2, "type");
            if (event.data)
            {
                lua_pushlstring(L, static_cast<const char*>(event.data), event.size);
                lua_setfield(L, -2, "data");
            }
            if (event.type == FOREST_WS_CLOSED || event.type == FOREST_WS_ERROR)
            {
                lua_pushinteger(L, event.code);
                lua_setfield(L, -2, "code");
                Close(L);
            }
            return 1;
        }
    }

    bool Bind(lua_State* L, const Vans::VansPluginHost& host)
    {
        if (!host.Contains(FOREST_WS_ID)) return true;
        auto service = host.Query(FOREST_WS_ID, FOREST_WS_INTERFACE, FOREST_WS_VERSION, sizeof(ForestWebSocketV1));
        auto* api = static_cast<const ForestWebSocketV1*>(service.api);
        if (!api || !api->connect || !api->send || !api->poll || !api->close) return false;
        if (luaL_newmetatable(L, SocketMeta))
        {
            const luaL_Reg methods[] = {
                {"send", Send}, {"poll", Poll}, {"close", Close}, {"__gc", Close}, {"__close", Close}, {nullptr, nullptr}};
            luaL_setfuncs(L, methods, 0);
            lua_pushvalue(L, -1);
            lua_setfield(L, -2, "__index");
        }
        lua_pop(L, 1);
        lua_getglobal(L, "vans");
        lua_newtable(L);
        new (lua_newuserdatauv(L, sizeof(Binding), 0)) Binding{service.instance, api};
        lua_pushvalue(L, -1);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &bindingKey);
        const luaL_Reg functions[] = {{"connect", Connect}, {nullptr, nullptr}};
        luaL_setfuncs(L, functions, 1);
        lua_setfield(L, -2, "websocket");
        lua_pop(L, 1);
        return true;
    }

    void Unbind(lua_State* L)
    {
        lua_rawgetp(L, LUA_REGISTRYINDEX, &bindingKey);
        auto* binding = static_cast<Binding*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (!binding) return;
        *binding = {};
        lua_pushnil(L);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &bindingKey);
        lua_getglobal(L, "vans");
        if (lua_istable(L, -1))
        {
            lua_pushliteral(L, "websocket");
            lua_pushnil(L);
            lua_rawset(L, -3);
        }
        lua_pop(L, 1);
    }
}
