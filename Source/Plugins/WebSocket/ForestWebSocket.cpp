#include "ForestWebSocket.h"
#include "ForestPlugin.h"
#include <windows.h>
#include <winhttp.h>
#include <array>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr size_t MaxConnections = 16;
    constexpr size_t MaxQueuedMessages = 64;
    constexpr size_t MaxQueuedBytes = 2 * FOREST_WS_MAX_MESSAGE;

    struct Endpoint
    {
        bool secure = false;
        INTERNET_PORT port = 0;
        std::wstring host, resource;
    };

    bool Parse(const char* url, Endpoint& endpoint)
    {
        if (!url || strnlen_s(url, 8193) > 8192 || std::strpbrk(url, " \t\r\n#\\")) return false;
        endpoint.secure = !std::strncmp(url, "wss://", 6);
        if (!endpoint.secure && std::strncmp(url, "ws://", 5)) return false;
        const char* authority = url + (endpoint.secure ? 6 : 5);
        if (std::strcspn(authority, "@/?") < std::strcspn(authority, "/?")) return false;
        std::string http = "http";
        http += url + 2;
        wchar_t wide[8200];
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, http.c_str(), -1, wide, 8200))
            return false;
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
        if (!WinHttpCrackUrl(wide, 0, 0, &parts) || !parts.dwHostNameLength || !parts.nPort)
            return false;
        endpoint.host.assign(parts.lpszHostName, parts.dwHostNameLength);
        endpoint.port = parts.nPort;
        endpoint.resource = L"/";
        if (parts.dwUrlPathLength) endpoint.resource.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (parts.dwExtraInfoLength) endpoint.resource.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        return true;
    }

    // Callbacks only publish completion records. The owner drives transitions via
    // poll, so no callback can invoke a script, a plugin consumer or another send.
    struct Completions
    {
        bool sent = false, headers = false, written = false, read = false;
        WINHTTP_WEB_SOCKET_STATUS received{};
        DWORD error = 0;
    };

    struct Message
    {
        std::string bytes;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
    };

    struct Connection
    {
        HINTERNET session = nullptr, server = nullptr, request = nullptr, socket = nullptr;
        HANDLE drained = nullptr;
        bool notify = false, terminal = false, writing = false, reading = false;
        std::mutex lock;
        Completions pending;
        std::array<char, 16384> chunk{};
        std::string partial, delivered;
        std::deque<Message> outgoing;
        size_t queued = 0;

        static void CALLBACK Status(HINTERNET, DWORD_PTR context, DWORD status, void* data, DWORD length)
        {
            if (!context) return;
            auto& c = *reinterpret_cast<Connection*>(context);
            std::lock_guard<std::mutex> guard(c.lock);
            switch (status)
            {
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE: c.pending.sent = true; break;
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: c.pending.headers = true; break;
            case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE: c.pending.written = true; break;
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
                if (length != sizeof(WINHTTP_WEB_SOCKET_STATUS) || !data)
                    c.pending.error = ERROR_INVALID_DATA;
                else
                {
                    c.pending.received = *static_cast<WINHTTP_WEB_SOCKET_STATUS*>(data);
                    c.pending.read = true;
                }
                break;
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
                c.pending.error = static_cast<WINHTTP_ASYNC_RESULT*>(data)->dwError;
                break;
            }
        }

        DWORD Begin(const Endpoint& endpoint)
        {
            drained = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!drained) return GetLastError();
            session = WinHttpOpen(L"ForestWebSocket/1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
            if (!session) return GetLastError();
            if (!WinHttpSetOption(session, WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT, &drained, sizeof(drained)))
                return GetLastError();
            notify = true;
            if (!WinHttpSetTimeouts(session, 5000, 10000, 10000, 15000)) return GetLastError();
            if (WinHttpSetStatusCallback(session, Status, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS, 0)
                == WINHTTP_INVALID_STATUS_CALLBACK) return GetLastError();
            server = WinHttpConnect(session, endpoint.host.c_str(), endpoint.port, 0);
            if (!server) return GetLastError();
            request = WinHttpOpenRequest(server, L"GET", endpoint.resource.c_str(), nullptr,
                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, endpoint.secure ? WINHTTP_FLAG_SECURE : 0);
            if (!request) return GetLastError();
            DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
            if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable)) ||
                !WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) ||
                !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                    WINHTTP_NO_REQUEST_DATA, 0, 0, reinterpret_cast<DWORD_PTR>(this)))
                return GetLastError();
            return 0;
        }

        void Cancel()
        {
            terminal = true;
            for (auto handle : {socket, request, server, session})
                if (handle) WinHttpCloseHandle(handle);
            socket = request = server = session = nullptr;
        }

        bool Drained() const
        {
            return !notify || WaitForSingleObject(drained, 0) == WAIT_OBJECT_0;
        }

        ~Connection()
        {
            Cancel();
            // This session-level signal follows the last callback, including
            // cancelled async I/O. Buffers and the DLL must outlive that callback.
            if (notify) WaitForSingleObject(drained, INFINITE);
            if (drained) CloseHandle(drained);
        }

        uint32_t End(ForestWsEvent& event, DWORD error)
        {
            event = {FOREST_WS_ERROR, error, nullptr, 0};
            Cancel();
            return FOREST_WS_OK;
        }

        DWORD BeginWrite()
        {
            if (writing || outgoing.empty()) return 0;
            auto& message = outgoing.front();
            writing = true;
            return WinHttpWebSocketSend(socket, message.type, message.bytes.empty() ? nullptr : message.bytes.data(),
                static_cast<DWORD>(message.bytes.size()));
        }

        uint32_t Poll(ForestWsEvent& event)
        {
            event = {};
            if (terminal) return FOREST_WS_EMPTY;
            Completions done;
            {
                std::lock_guard<std::mutex> guard(lock);
                done = pending;
                pending = {};
            }
            if (done.error) return End(event, done.error);
            if (done.sent && !WinHttpReceiveResponse(request, nullptr))
                return End(event, GetLastError());
            if (done.headers)
            {
                DWORD status = 0, size = sizeof(status);
                if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
                    return End(event, GetLastError());
                if (status != 101) return End(event, ERROR_WINHTTP_INVALID_SERVER_RESPONSE);
                socket = WinHttpWebSocketCompleteUpgrade(request, reinterpret_cast<DWORD_PTR>(this));
                if (!socket) return End(event, GetLastError());
                WinHttpCloseHandle(request);
                request = nullptr;
                event.type = FOREST_WS_OPEN;
            }
            if (!socket) return FOREST_WS_EMPTY;
            if (done.written && writing)
            {
                queued -= outgoing.front().bytes.size();
                outgoing.pop_front();
                writing = false;
            }
            bool ready = done.headers;
            if (done.read)
            {
                reading = false;
                const auto type = done.received.eBufferType;
                if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
                {
                    USHORT code = 0;
                    char reason[124];
                    DWORD length = 0;
                    const auto result = WinHttpWebSocketQueryCloseStatus(socket, &code, reason, sizeof(reason), &length);
                    if (result) return End(event, result);
                    delivered.assign(reason, length);
                    event = {FOREST_WS_CLOSED, code, delivered.data(), length};
                    WinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
                    Cancel();
                    return FOREST_WS_OK;
                }
                const DWORD count = done.received.dwBytesTransferred;
                if (count > chunk.size() || count + partial.size() > FOREST_WS_MAX_MESSAGE)
                    return End(event, ERROR_BUFFER_OVERFLOW);
                partial.append(chunk.data(), count);
                if (type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE ||
                    type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
                {
                    delivered.swap(partial);
                    partial.clear();
                    event.type = type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE ? FOREST_WS_BINARY : FOREST_WS_TEXT;
                    event.data = delivered.data();
                    event.size = static_cast<uint32_t>(delivered.size());
                    ready = true;
                }
            }
            if (!reading)
            {
                reading = true;
                if (const auto code = WinHttpWebSocketReceive(socket, chunk.data(),
                    static_cast<DWORD>(chunk.size()), nullptr, nullptr)) return End(event, code);
            }
            if (const auto code = BeginWrite()) return End(event, code);
            return ready ? FOREST_WS_OK : FOREST_WS_EMPTY;
        }
    };

    struct Client
    {
        uint64_t next = 0;
        std::unordered_map<uint64_t, std::unique_ptr<Connection>> connections;
        std::vector<std::unique_ptr<Connection>> retiring;

        Client() { retiring.reserve(MaxConnections); }
        void Reap()
        {
            for (auto i = retiring.begin(); i != retiring.end();)
                if ((*i)->Drained()) i = retiring.erase(i);
                else ++i;
        }
        Connection* Find(uint64_t id)
        {
            const auto it = connections.find(id);
            return it == connections.end() ? nullptr : it->second.get();
        }
    };

    uint32_t Connect(void* context, const char* url, uint64_t* id) noexcept
    {
        if (!context || !id) return FOREST_WS_INVALID;
        *id = 0;
        try
        {
            Endpoint endpoint;
            if (!Parse(url, endpoint)) return FOREST_WS_INVALID;
            auto& client = *static_cast<Client*>(context);
            client.Reap();
            if (client.connections.size() + client.retiring.size() >= MaxConnections) return FOREST_WS_LIMIT;
            auto c = std::make_unique<Connection>();
            if (const auto error = c->Begin(endpoint))
            {
                std::lock_guard<std::mutex> guard(c->lock);
                c->pending.error = error;
            }
            const auto next = ++client.next;
            client.connections.emplace(next, std::move(c));
            *id = next;
            return FOREST_WS_OK;
        }
        catch (...) { return FOREST_WS_FAILED; }
    }

    uint32_t Send(void* context, uint64_t id, const void* data, uint32_t size, uint32_t binary) noexcept
    {
        if (!context || (size && !data) || binary > 1) return FOREST_WS_INVALID;
        auto* c = static_cast<Client*>(context)->Find(id);
        if (!c || !c->socket || c->terminal) return FOREST_WS_NOT_OPEN;
        if (size > FOREST_WS_MAX_MESSAGE) return FOREST_WS_LIMIT;
        if (c->outgoing.size() >= MaxQueuedMessages || c->queued + size > MaxQueuedBytes) return FOREST_WS_BUSY;
        const auto* bytes = size ? static_cast<const char*>(data) : "";
        if (!binary && size && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, size, nullptr, 0))
            return FOREST_WS_INVALID;
        try
        {
            c->outgoing.push_back({std::string(bytes, size),
                binary ? WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE});
            c->queued += size;
            if (const auto error = c->BeginWrite())
            {
                std::lock_guard<std::mutex> guard(c->lock);
                c->pending.error = error;
                return FOREST_WS_FAILED;
            }
            return FOREST_WS_OK;
        }
        catch (...) { return FOREST_WS_FAILED; }
    }

    uint32_t Poll(void* context, uint64_t id, ForestWsEvent* event) noexcept
    {
        if (!context || !event) return FOREST_WS_INVALID;
        auto& client = *static_cast<Client*>(context);
        client.Reap();
        auto* c = client.Find(id);
        if (!c) return FOREST_WS_NOT_OPEN;
        try { return c->Poll(*event); }
        catch (...) { return c->End(*event, ERROR_OUTOFMEMORY); }
    }

    void Close(void* context, uint64_t id) noexcept
    {
        if (!context) return;
        auto& client = *static_cast<Client*>(context);
        auto it = client.connections.find(id);
        if (it == client.connections.end()) return;
        auto& c = *it->second;
        if (c.socket) WinHttpWebSocketClose(c.socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        c.Cancel();
        client.retiring.emplace_back(std::move(it->second));
        client.connections.erase(it);
        client.Reap();
    }

    const ForestWebSocketV1 api{sizeof(ForestWebSocketV1), Connect, Send, Poll, Close};
    void* Create() noexcept { try { return new Client; } catch (...) { return nullptr; } }
    void Destroy(void* instance) noexcept { delete static_cast<Client*>(instance); }
    const void* Query(void*, const char* name, uint32_t version) noexcept
    {
        return name && !std::strcmp(name, FOREST_WS_INTERFACE) && version == FOREST_WS_VERSION ? &api : nullptr;
    }
    const ForestPluginDescriptor descriptor{
        sizeof(ForestPluginDescriptor), FOREST_PLUGIN_ABI, FOREST_WS_ID, Create, Destroy, Query};
}

extern "C" __declspec(dllexport) const ForestPluginDescriptor* ForestPlugin_GetDescriptor()
{
    return &descriptor;
}
