#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace Vans
{
    struct VansShaderArtifactSelection;
}

namespace VansGraphics
{
    struct VansShaderEntry;

    struct VansShaderTargetCapabilities
    {
        bool screenProbeRayQuery = false;
    };

    // A Windows distribution serves both device paths. The running device
    // decides which optional program to load.
    inline constexpr VansShaderTargetCapabilities VansWindowsShaderTarget{true};

    enum class VansBuiltInShaderSet { Startup, Package };

    enum class VansGIWorldProgram : std::uint8_t
    {
        Texture, Geometry, Trace, Lighting, ReceiverVisibility, ReceiverBias, Atlas, State, Count
    };

    inline constexpr char VansGIWorldShaderDirectory[] = "GIWorld";

    VansShaderEntry MakeGIWorldShaderEntry(VansGIWorldProgram program);

    void VisitBuiltInShaderPrograms(VansShaderTargetCapabilities target, VansBuiltInShaderSet set,
        const std::function<void(VansShaderEntry&&)>& visit);

    bool PrepareShaderProgramForCook(const std::string& programId,
        const std::filesystem::path& sourceFolder, const std::vector<std::filesystem::path>& explicitFiles,
        const std::filesystem::path& includeRoot, const std::filesystem::path& artifactRoot,
        Vans::VansShaderArtifactSelection& selection, std::string& error);

    bool PrepareBuiltInShaderArtifacts(const std::filesystem::path& engineRoot,
        const std::filesystem::path& artifactRoot, VansShaderTargetCapabilities target,
        std::vector<Vans::VansShaderArtifactSelection>& output, std::string& error);
}

