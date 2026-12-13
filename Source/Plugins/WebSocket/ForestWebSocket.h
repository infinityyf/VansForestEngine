#pragma once
#include <stdint.h>

#define FOREST_WS_ID "websocket"
#define FOREST_WS_INTERFACE "forest.websocket"
#define FOREST_WS_VERSION 1u
#define FOREST_WS_MAX_MESSAGE (1024u * 1024u)

enum ForestWsResult {
    FOREST_WS_OK, FOREST_WS_EMPTY, FOREST_WS_INVALID, FOREST_WS_NOT_OPEN,
    FOREST_WS_LIMIT, FOREST_WS_BUSY, FOREST_WS_FAILED
};
enum ForestWsEventType {
    FOREST_WS_OPEN, FOREST_WS_TEXT, FOREST_WS_BINARY, FOREST_WS_CLOSED, FOREST_WS_ERROR
};

typedef struct ForestWsEvent {
    uint32_t type;
    uint32_t code; // Win32 error or WebSocket close status
    const void* data;
    uint32_t size;
} ForestWsEvent;

// Calls on one owner thread. Handles are scoped to the plugin instance.
// Event data is valid until the next poll or close on that connection.
typedef struct ForestWebSocketV1 {
    uint32_t size;
    uint32_t (*connect)(void*, const char* url, uint64_t* handle);
    uint32_t (*send)(void*, uint64_t handle, const void* data, uint32_t size, uint32_t binary);
    uint32_t (*poll)(void*, uint64_t handle, ForestWsEvent* event);
    void (*close)(void*, uint64_t handle);
} ForestWebSocketV1;
