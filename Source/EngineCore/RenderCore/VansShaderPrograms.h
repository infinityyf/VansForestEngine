#pragma once

#include "VansRenderBootstrapSettings.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace Vans
{
    struct VansShaderArtifactSelection;
    struct VansShaderCompileRequest;
}

namespace VansGraphics
{
    struct VansShaderEntry;
    struct VansPathTracingConfig;

    struct VansShaderTargetCapabilities
    {
        bool rayTracing = false;
        bool screenProbeRayQuery = false;
        bool depthOfField = true;
        bool debugPreviews = true;
        VansSceneFeatures features{};
        VansLightingFeatures lightingFeatures{};
        const VansPathTracingConfig* packagePathTracing = nullptr; // Borrowed for synchronous cook. Null enumerates all variants.
    };

    // A Windows distribution serves both device paths. The running device
    // decides which optional program to load.
    inline constexpr VansShaderTargetCapabilities VansWindowsShaderTarget{true, true};

    enum class VansBuiltInShaderSet { Startup, Package };

    enum class VansGIWorldProgram : std::uint8_t
    {
        Texture, Geometry, Trace, Lighting, ReceiverVisibility, ReceiverBias, Atlas, State, Count
    };

    VansShaderEntry MakeGIWorldShaderEntry(VansGIWorldProgram program);
    void AddShaderIncludeRoots(Vans::VansShaderCompileRequest& request, const std::filesystem::path& root);
    enum class VansPathTracingProgram : std::uint8_t
    {
        LightPower, Reference, Skin, ReferenceCloth, ReGIR, LocalPower, Realtime, RealtimeCloth,
        Neural, NeuralCloth, Replay, ReplayCloth, SharcUpdate, SharcUpdateCloth, SharcResolve, SharcQuery, SharcQueryCloth,
        CameraVolume, CameraVolumeCloth, VisibleCameraVolume, VisibleCameraVolumeCloth,
        VisibleRealtime, VisibleRealtimeCloth, TreeWind, Grass, Terrain
    };
    VansShaderEntry MakePathTracingShaderEntry(VansPathTracingProgram program);
    VansShaderEntry MakeGIOffscreenLightingShaderEntry(bool worldEnabled);

    void VisitBuiltInShaderPrograms(VansShaderTargetCapabilities target, VansBuiltInShaderSet set,
        const std::function<void(VansShaderEntry&&)>& visit);

    bool PrepareShaderProgramForCook(const std::string& programId,
        const std::filesystem::path& sourceFolder, const std::vector<std::filesystem::path>& explicitFiles,
        const std::filesystem::path& includeRoot, const std::filesystem::path& artifactRoot,
        Vans::VansShaderArtifactSelection& selection, std::string& error,
        std::vector<std::filesystem::path>* sourceInputs = nullptr, const std::vector<std::string>& featureDefines = {},
        const std::filesystem::path& definitionPath = {}, bool inlineKernel = false);

    bool PrepareBuiltInShaderArtifacts(const std::filesystem::path& engineRoot,
        const std::filesystem::path& artifactRoot, VansShaderTargetCapabilities target,
        std::vector<Vans::VansShaderArtifactSelection>& output, std::string& error);
}

