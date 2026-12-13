#pragma once
#include <stdint.h>

// C ABI. The caller owns the module and destroys instances before unloading.
// Function pointers, interface tables and descriptors are borrowed. Never pass
// C++ ownership or exceptions across this boundary.
#define FOREST_PLUGIN_ABI 1u
#define FOREST_PLUGIN_ENTRY "ForestPlugin_GetDescriptor"

typedef struct ForestPluginDescriptor {
    uint32_t size;
    uint32_t abi;
    const char* id;
    void* (*create)(void);
    void (*destroy)(void* instance);
    const void* (*query)(void* instance, const char* name, uint32_t version);
} ForestPluginDescriptor;

typedef const ForestPluginDescriptor* (*ForestPluginEntry)(void);

#ifdef FOREST_PLUGIN_BUILD
#ifdef __cplusplus
extern "C"
#endif
__declspec(dllexport) const ForestPluginDescriptor* ForestPlugin_GetDescriptor(void);
#endif
