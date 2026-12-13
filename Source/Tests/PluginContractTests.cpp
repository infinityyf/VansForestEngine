#include "../EngineCore/PluginCore/VansPluginHost.h"
#include "../EngineCore/ScriptCore/VansLuaWebSocketBridge.h"
#include "../EngineCore/ProjectSystem/Serialization/VansProjectConfigJsonCodec.h"
#include "../EngineCore/ProjectSystem/VansProjectConfig.h"
#include "../Plugins/WebSocket/ForestWebSocket.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

namespace
{
    void Check(bool ok, const std::string& message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    int Idle(lua_State*)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return 0;
    }

    void Script(lua_State* L, const char* text)
    {
        if (luaL_dostring(L, text) != LUA_OK) throw std::runtime_error(lua_tostring(L, -1));
    }

    void Run(const std::string& endpoint)
    {
        using namespace Vans;
        namespace Bridge = VansRuntime::VansLuaWebSocketBridge;
        std::string error;
        VansProjectConfig config;
        config.SetDefaults("PluginProbe");
        auto json = VansProjectConfigJsonCodec::EncodeProjectConfig(config);
        Check(!json.contains("plugins"), "offline project changed");
        json["plugins"] = {"websocket"};
        Check(VansProjectConfigJsonCodec::DecodeProjectConfig(json, config, error), error);
        Check(VansProjectConfigJsonCodec::EncodeProjectConfig(config)["plugins"] == json["plugins"], "lost plugins");
        auto ids = config.plugins;
        for (auto bad : {"../websocket", "a/b", "A", "evil.dll", "", "a:b"})
        {
            json["plugins"] = {bad};
            Check(!VansProjectConfigJsonCodec::DecodeProjectConfig(json, config, error), "bad name");
        }

        VansPluginHost host;
        Check(host.Start({}, error) && !host.Active(), "offline");
        Check(!host.Start({"websocket", "websocket"}, error), "duplicate");
        Check(!host.Start({"websocket", "missing_contract_plugin"}, error) && !host.Active(), "failed rollback");
        Check(host.Start(ids, error), error);
        Check(!host.Query(FOREST_WS_ID, FOREST_WS_INTERFACE, FOREST_WS_VERSION + 1, 0).api, "version");
        Check(!host.Query(FOREST_WS_ID, FOREST_WS_INTERFACE, 1, 4096).api, "size");
        const auto service = host.Query(FOREST_WS_ID, FOREST_WS_INTERFACE, 1, sizeof(ForestWebSocketV1));
        Check(service.api != nullptr, "no native service");
        const auto* api = static_cast<const ForestWebSocketV1*>(service.api);
        uint64_t handle = 0;
        Check(api->connect(service.instance, (endpoint + "/echo?test=1").c_str(), &handle) == FOREST_WS_OK, "native connect");
        bool echoed = false;
        for (int step = 0; step < 5000 && !echoed; ++step)
        {
            ForestWsEvent event{};
            const auto status = api->poll(service.instance, handle, &event);
            if (status == FOREST_WS_EMPTY) { Idle(nullptr); continue; }
            Check(status == FOREST_WS_OK, "native poll");
            if (event.type == FOREST_WS_OPEN)
                Check(api->send(service.instance, handle, "a\0b", 3, 1) == FOREST_WS_OK, "native send");
            else if (event.type == FOREST_WS_BINARY)
                echoed = event.size == 3 && !std::memcmp(event.data, "a\0b", 3);
            else throw std::runtime_error("native event " + std::to_string(event.type) + " code " + std::to_string(event.code));
        }
        Check(echoed, "native echo timeout");
        api->close(service.instance, handle);
        std::cout << "PASS config, rollback, interface and native binary echo" << std::endl;

        std::unique_ptr<lua_State, decltype(&lua_close)> vm(luaL_newstate(), lua_close);
        auto* L = vm.get();
        luaL_openlibs(L);
        lua_newtable(L);
        lua_setglobal(L, "vans");
        lua_pushstring(L, endpoint.c_str());
        lua_setglobal(L, "base");
        lua_pushcfunction(L, Idle);
        lua_setglobal(L, "idle");
        Check(Bridge::Bind(L, host), "bridge");
        Script(L, R"lua(
            function wait_event(s, kind)
                for i = 1, 5000 do
                    local e, err = s:poll()
                    assert(not err, err)
                    if e then
                        assert(e.type == kind, kind.." expected, got "..e.type.." "..tostring(e.code))
                        return e
                    end
                    idle()
                end
                error("timed out waiting for "..kind)
            end
            connect = vans.websocket.connect
            assert(not connect("https://example.invalid"))
            assert(not connect(base.."/bad\0url"))
            assert(not connect("ws://user:pass@127.0.0.1"))
            local s = assert(connect(base.."/echo?test=1"))
            assert(not s:send("before-open"))
            wait_event(s,"open")
            local binary = string.rep("\0\255", 40000)
            assert(not s:send("\255"))
            assert(not s:send(string.rep("a",1048577)))
            assert(s:send("hello 你好 世界"))
            assert(s:send(binary, true))
            assert(s:send(""))
            assert(s:send("end-test"))
            assert(wait_event(s,"text").data == "hello 你好 世界")
            assert(wait_event(s,"binary").data == binary)
            assert(wait_event(s,"text").data == "")
            local e = wait_event(s,"closed")
            assert(e.code == 1000 and e.data == "done")
            s:close()
            assert(not s:send("closed"))
            print("PASS Lua text, binary, queue order, fragments, empty payload, peer close")
            for _,path in ipairs({"/reject","/large"}) do
                local other = assert(connect(base..path))
                if path == "/large" then wait_event(other,"open") end
                assert(wait_event(other,"error").code > 0)
            end
            local full = assert(connect(base.."/echo?test=1"))
            wait_event(full,"open")
            for i=1,64 do assert(full:send("msg")) end
            local ok,err = full:send("too many")
            assert(not ok and err == "queue_full")
            full:close()
            saved = assert(connect(base.."/echo?test=1"))
            wait_event(saved,"open")
            assert(saved:send("pending"))
            print("PASS rejected handshake, oversize receive, queue limits")
        )lua");
        Bridge::Unbind(L);
        host.Stop();
        Check(Bridge::Bind(L, host), "inactive bridge");
        Script(L, "assert(vans.websocket == nil)");
        Check(host.Start(ids, error), error);
        Check(Bridge::Bind(L, host), "rebind");
        Script(L, R"lua(
            assert(not saved:send("late"))
            assert(not connect(base))
            saved:close()
            local s = assert(vans.websocket.connect(base.."/echo?test=1"))
            wait_event(s,"open")
            s:close()
            pending = assert(vans.websocket.connect(base.."/echo?test=1"))
        )lua");
        Bridge::Unbind(L);
        host.Stop();
        Script(L, "assert(vans.websocket == nil); pending:close(); collectgarbage()");
        std::cout << "PASS restart, stale handles, pending I/O and unload" << std::endl;

        // A second VM may have the same numeric socket IDs. Unloading one
        // session must not invalidate the other session's function table.
        std::unique_ptr<lua_State, decltype(&lua_close)> second(luaL_newstate(), lua_close);
        auto* other = second.get();
        luaL_openlibs(other);
        Script(other, "vans = {}");
        VansPluginHost sibling;
        Check(host.Start(ids, error) && sibling.Start(ids, error), error);
        Check(Bridge::Bind(L, host) && Bridge::Bind(other, sibling), "parallel bindings");
        Script(other, "saved_connect = vans.websocket.connect");
        Bridge::Unbind(L);
        host.Stop();
        lua_pushstring(other, (endpoint + "/echo?test=1").c_str());
        lua_setglobal(other, "url");
        Script(other, "local s = assert(saved_connect(url)); s:close()");
        Bridge::Unbind(other);
        sibling.Stop();
        Script(other, "assert(not saved_connect(url))");
        std::cout << "PASS independent hosts and Lua states" << std::endl;
    }
}

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    try { Run(argv[1]); return 0; }
    catch (const std::exception& e) { std::cerr << "FAIL " << e.what() << std::endl; return 1; }
}
