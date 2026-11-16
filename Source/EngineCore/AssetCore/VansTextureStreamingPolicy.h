#pragma once

#include <optional>
#include <string_view>

namespace Vans
{
enum class VansTextureStreamingMode { Disabled, ExplicitNodes, SupportedDomains };
enum class VansTextureStreamingNode { Inherit, Allow, Resident };
enum class VansTextureStreamFallback { None, White, Normal, Black };

inline std::optional<VansTextureStreamingMode> ParseTextureStreamingMode(std::string_view value)
{
    if (value == "Disabled") return VansTextureStreamingMode::Disabled;
    if (value == "ExplicitNodes") return VansTextureStreamingMode::ExplicitNodes;
    if (value == "SupportedDomains") return VansTextureStreamingMode::SupportedDomains;
    return std::nullopt;
}

inline const char* TextureStreamingModeName(VansTextureStreamingMode value)
{
    switch (value)
    {
    case VansTextureStreamingMode::ExplicitNodes: return "ExplicitNodes";
    case VansTextureStreamingMode::SupportedDomains: return "SupportedDomains";
    case VansTextureStreamingMode::Disabled: return "Disabled";
    }
    return "Disabled";
}

inline std::optional<VansTextureStreamingNode> ParseTextureStreamingNode(std::string_view value)
{
    if (value == "Inherit") return VansTextureStreamingNode::Inherit;
    if (value == "Allow") return VansTextureStreamingNode::Allow;
    if (value == "Resident") return VansTextureStreamingNode::Resident;
    return std::nullopt;
}

inline const char* TextureStreamingNodeName(VansTextureStreamingNode value)
{
    switch (value)
    {
    case VansTextureStreamingNode::Inherit: return "Inherit";
    case VansTextureStreamingNode::Allow: return "Allow";
    case VansTextureStreamingNode::Resident: return "Resident";
    }
    return "Inherit";
}

inline bool AllowsModelTextureStreaming(VansTextureStreamingMode mode, VansTextureStreamingNode node)
{
    return node != VansTextureStreamingNode::Resident &&
        (mode == VansTextureStreamingMode::SupportedDomains ||
            (mode == VansTextureStreamingMode::ExplicitNodes && node == VansTextureStreamingNode::Allow));
}
}
