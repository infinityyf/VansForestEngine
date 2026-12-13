#pragma once
#include "ForestPlugin.h"
#include <filesystem>
#include <string>
#include <vector>

namespace Vans
{
    // One owner thread and one set of instances per runtime session.
    class VansPluginHost final
    {
    public:
        VansPluginHost() = default;
        ~VansPluginHost() { Stop(); }
        VansPluginHost(const VansPluginHost&) = delete;
        VansPluginHost& operator=(const VansPluginHost&) = delete;

        static bool ValidateIds(const std::vector<std::string>& ids, std::string& error);
        static std::filesystem::path RelativeBinary(const std::string& id);
        bool Start(const std::vector<std::string>& ids, std::string& error);
        void Stop() noexcept;
        bool Active() const { return !m_Modules.empty(); }
        bool Contains(const char* id) const;

        // Valid until Stop. Each interface starts with a uint32_t byte size.
        struct Interface { void* instance; const void* api; };
        Interface Query(const char* id, const char* name, uint32_t version, uint32_t minSize) const;

    private:
        struct Module
        {
            void* library = nullptr;
            const ForestPluginDescriptor* descriptor = nullptr;
            void* instance = nullptr;
        };
        std::vector<Module> m_Modules;
    };
}
