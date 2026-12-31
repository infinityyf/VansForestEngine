#pragma once
#include <cstdlib>

namespace VansGraphics
{
#ifdef FOREST_SHIPPING
    inline constexpr bool kRenderDiagnostics = false;
    constexpr const char* RenderDiagnosticOption(const char*) noexcept { return nullptr; }
#else
    inline constexpr bool kRenderDiagnostics = true;
    inline const char* RenderDiagnosticOption(const char* name) noexcept { return std::getenv(name); }
#endif

    inline bool ProfileDrawPackets()
    {
        static const bool enabled = [] {
            const char* value = RenderDiagnosticOption("FORESTENGINE_DRAW_PACKET_PROFILE");
            return value && value[0] == '1' && !value[1];
        }();
        return enabled;
    }
}
