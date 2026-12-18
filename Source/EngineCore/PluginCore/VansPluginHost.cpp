#include "VansPluginHost.h"
#include "../VansWindowsModulePath.h"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace Vans
{
    bool VansPluginHost::ValidateIds(const std::vector<std::string>& ids, std::string& error)
    {
        std::unordered_set<std::string> seen;
        for (const auto& id : ids)
        {
            if (id.empty() || id.size() > 48 || id.front() < 'a' || id.front() > 'z' ||
                id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos ||
                !seen.insert(id).second)
            {
                error = "/plugins: expected unique plugin IDs matching [a-z][a-z0-9_]{0,47}";
                return false;
            }
        }
        return true;
    }

    std::filesystem::path VansPluginHost::RelativeBinary(const std::string& id)
    {
        return std::filesystem::path("Plugins") / ("ForestPlugin_" + id + ".dll");
    }

    bool VansPluginHost::Start(const std::vector<std::string>& ids, std::string& error)
    {
        error.clear();
        if (Active()) { error = "Plugin host already active"; return false; }
        if (!ValidateIds(ids, error)) return false;
        if (ids.empty()) return true;

        // Project files can select IDs only. Never search the project, PATH or cwd.
        wchar_t path[32768];
        const DWORD length = GetModuleFileNameW(nullptr, path, 32768);
        if (!length || length >= 32768) { error = "Cannot resolve plugin directory"; return false; }
        const auto binaries = std::filesystem::path(path).parent_path();
        VansPluginHost staged;
        staged.m_Modules.reserve(ids.size());
        for (const auto& id : ids)
        {
            const auto file = VansWindowsModulePath((binaries / RelativeBinary(id)).native());
            auto& module = staged.m_Modules.emplace_back();
            HMODULE dll = LoadLibraryExW(file.c_str(), nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!dll)
            {
                const auto code = GetLastError();
                error = "Cannot load plugin " + id + " (Win32 " + std::to_string(code) + ")";
                return false;
            }
            module.library = dll;
            const auto entry = reinterpret_cast<ForestPluginEntry>(GetProcAddress(dll, FOREST_PLUGIN_ENTRY));
            const auto* desc = entry ? entry() : nullptr;
            if (!desc || desc->size < sizeof(ForestPluginDescriptor) || desc->abi != FOREST_PLUGIN_ABI ||
                !desc->id || id != desc->id || !desc->create || !desc->destroy || !desc->query)
            {
                error = "Invalid plugin descriptor or ABI for " + id;
                return false;
            }
            module.descriptor = desc;
            module.instance = desc->create();
            if (!module.instance) { error = "Cannot initialize plugin " + id; return false; }
        }
        m_Modules.swap(staged.m_Modules);
        return true;
    }

    void VansPluginHost::Stop() noexcept
    {
        while (!m_Modules.empty())
        {
            const Module module = m_Modules.back();
            m_Modules.pop_back();
            if (module.instance) module.descriptor->destroy(module.instance);
            if (module.library) FreeLibrary(static_cast<HMODULE>(module.library));
        }
    }

    bool VansPluginHost::Contains(const char* id) const
    {
        return std::any_of(m_Modules.begin(), m_Modules.end(), [id](const Module& m) {
            return !std::strcmp(id, m.descriptor->id);
        });
    }

    VansPluginHost::Interface VansPluginHost::Query(
        const char* id, const char* name, uint32_t version, uint32_t minSize) const
    {
        for (const auto& module : m_Modules)
        {
            if (std::strcmp(id, module.descriptor->id)) continue;
            const void* api = module.descriptor->query(module.instance, name, version);
            if (api && *static_cast<const uint32_t*>(api) >= minSize)
                return {module.instance, api};
        }
        return {};
    }
}
