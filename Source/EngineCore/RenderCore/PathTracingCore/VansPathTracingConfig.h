#pragma once

#include <cstdint>
#include <string>

namespace VansGraphics
{
    // 三个实际执行模式，避免 Raster 与 PT execution 开关形成无效组合。
    enum class VansRenderMode : std::uint8_t { Raster, PathTracing, PathTracingReference };

    inline constexpr const char* RenderModeName(VansRenderMode mode)
    {
        switch (mode)
        {
        case VansRenderMode::Raster: return "Raster";
        case VansRenderMode::PathTracing: return "PathTracing";
        case VansRenderMode::PathTracingReference: return "PathTracingReference";
        }
        return "Invalid";
    }

    enum class VansPathDenoiser : std::uint8_t { Off, NRDRelax, DLSSRR };
    inline constexpr const char* PathDenoiserName(VansPathDenoiser value)
    {
        return value == VansPathDenoiser::DLSSRR ? "DLSSRR" : value == VansPathDenoiser::NRDRelax ? "NRDRelax" : "Off";
    }

    enum class VansPathIndirect : std::uint8_t { PathTrace, NRC, ReSTIRPT, SHaRC };
    inline constexpr const char* PathIndirectName(VansPathIndirect value)
    {
        if (value == VansPathIndirect::SHaRC) return "SHaRC";
        return value == VansPathIndirect::ReSTIRPT ? "ReSTIRPT" : value == VansPathIndirect::NRC ? "NRC" : "PathTrace";
    }

    struct VansPathTracingRealtime
    {
        float cellSizeMeters = 2.f, coverageRadiusMeters = 256.f;
        std::uint32_t lightsPerCell = 64, buildCandidates = 32;
        std::uint32_t localSamples = 8, environmentSamples = 1;
        std::uint32_t spatialSamples = 4, spatialRadiusPixels = 16, maxHistoryFrames = 16;
        float relativeDepthTolerance = .05f, normalThresholdCos = .9f;
        VansPathDenoiser denoiser = VansPathDenoiser::NRDRelax;
        VansPathIndirect indirect = VansPathIndirect::PathTrace;
        std::uint32_t trainingIterations = 4, trainingMaxBounces = 16;
        float terminationThreshold = .1f;
        std::uint32_t sharcLog2Entries = 20, sharcDownscale = 4, sharcFrames = 16, sharcStale = 32;
        float sharcScale = 32.f;
        bool UsesReplay() const { return indirect == VansPathIndirect::ReSTIRPT && maxHistoryFrames != 0; }
    };

    struct VansPathTracingConfig
    {
        VansRenderMode mode = VansRenderMode::Raster;
        std::uint32_t samplesPerPixel = 1;
        std::uint32_t maxBounces = 8;
        std::uint32_t rrStartBounce = 3;
        std::uint32_t targetSamples = 1024; // 0：参考模式持续积累。
        std::uint32_t seed = 0;
        std::uint32_t memoryBudgetMiB = 512;
        VansPathTracingRealtime realtime;

        bool RequestsRR() const { return mode == VansRenderMode::PathTracing && realtime.denoiser == VansPathDenoiser::DLSSRR; }
        bool RequestsSHaRC() const { return mode == VansRenderMode::PathTracing && realtime.indirect == VansPathIndirect::SHaRC; }
        bool RequestsNRC() const { return mode == VansRenderMode::PathTracing && realtime.indirect == VansPathIndirect::NRC; }
    };

    // Serialization, validation and editor share the member types, names and ranges.
    template<class Config, class Visitor>
    inline void VisitPathTracingFields(Config& c, Visitor field)
    {
        field("samplesPerPixel", u8"每像素采样数", c.samplesPerPixel, 1u, 64u);
        field("maxBounces", u8"最大散射次数", c.maxBounces, 1u, 32u);
        field("rrStartBounce", u8"概率终止起始次数", c.rrStartBounce, 1u, 32u);
        field("targetSamples", u8"参考积累目标（0为持续）", c.targetSamples, 0u, 1073741824u);
        field("seed", u8"采样种子", c.seed, 0u, UINT32_MAX);
        field("memoryBudgetMiB", u8"额外显存预算（MiB）", c.memoryBudgetMiB, 64u, 4096u);
    }

    template<class Config, class Visitor>
    inline void VisitRealtimeFields(Config& c, Visitor field)
    {
        field("cellSizeMeters", u8"ReGIR 中心直径（米）", c.cellSizeMeters, .1f, 32.f);
        field("coverageRadiusMeters", u8"ReGIR 覆盖半径（米）", c.coverageRadiusMeters, 16.f, 8192.f);
        field("lightsPerCell", u8"每格灯光样本", c.lightsPerCell, 8u, 512u);
        field("buildCandidates", u8"每个网格样本候选数", c.buildCandidates, 1u, 256u);
        field("localSamples", u8"局部光候选数", c.localSamples, 1u, 64u);
        field("environmentSamples", u8"天空候选数", c.environmentSamples, 1u, 16u);
        field("spatialSamples", u8"空间邻居数（0 关闭）", c.spatialSamples, 0u, 8u);
        field("spatialRadiusPixels", u8"空间半径（像素）", c.spatialRadiusPixels, 1u, 128u);
        field("maxHistoryFrames", u8"历史帧上限（0 关闭）", c.maxHistoryFrames, 0u, 254u);
        field("relativeDepthTolerance", u8"相对深度容差", c.relativeDepthTolerance, 0.f, .2f);
        field("normalThresholdCos", u8"法线夹角余弦阈值", c.normalThresholdCos, 0.f, 1.f);
        field("denoiser", u8"实时降噪", c.denoiser, VansPathDenoiser::Off, VansPathDenoiser::DLSSRR);
    }

    template<class Config, class Visitor>
    inline void VisitNRCFields(Config& c, Visitor field)
    {
        field("trainingIterations", u8"NRC 每帧训练次数", c.trainingIterations, 1u, 8u);
        field("trainingMaxBounces", u8"NRC 训练路径上限", c.trainingMaxBounces, 2u, 32u);
        field("terminationThreshold", u8"NRC 路径终止阈值", c.terminationThreshold, .01f, 1.f);
    }

    template<class Config, class Visitor>
    inline void VisitSHaRCFields(Config& c, Visitor field)
    {
        field("log2Entries", u8"SHaRC 容量指数", c.sharcLog2Entries, 16u, 23u);
        field("downscale", u8"SHaRC 更新降采样", c.sharcDownscale, 1u, 8u);
        field("frames", u8"SHaRC 累积帧数", c.sharcFrames, 1u, 128u);
        field("stale", u8"SHaRC 过期帧数", c.sharcStale, 8u, 256u);
        field("scale", u8"SHaRC 空间精度", c.sharcScale, 1.f, 100.f);
    }

    inline bool ValidatePathTracingConfig(const VansPathTracingConfig& config, std::string& error)
    {
        if (config.mode != VansRenderMode::Raster && config.mode != VansRenderMode::PathTracing &&
            config.mode != VansRenderMode::PathTracingReference)
        { error = "pathTracing.mode is invalid"; return false; }
        error.clear();
        const auto check = [&](const char* name, const char*, auto value, auto low, auto high) {
            if (!(value >= low && value <= high) && error.empty())
                error = std::string("pathTracing.") + name + " is outside its supported range";
        };
        VisitPathTracingFields(config, check);
        VisitRealtimeFields(config.realtime, check);
        VisitNRCFields(config.realtime, check);
        VisitSHaRCFields(config.realtime, check);
        if (config.realtime.indirect>VansPathIndirect::SHaRC)
        { error = "Unknown pathTracing.realtime.indirect"; return false; }
        if (!error.empty()) return false;
        if (config.RequestsRR() && (config.samplesPerPixel!=1 || config.realtime.indirect!=VansPathIndirect::PathTrace))
        { error = "Ray reconstruction requires a single fresh PathTrace sample"; return false; }
        if (config.rrStartBounce > config.maxBounces)
        { error = "pathTracing.rrStartBounce must not exceed maxBounces"; return false; }
        if (config.mode == VansRenderMode::PathTracing && config.samplesPerPixel > 8)
        { error = "Real-time path tracing supports at most 8 samples per pixel"; return false; }
        return true;
    }

    struct VansPathTracingCapabilities
    {
        bool hardwareSupported = false;
        bool rendererAvailable = false;
        std::string reason;
        const char* nrcUnavailable = nullptr;
        const char* sharcUnavailable = nullptr;
    };
    struct VansPathTracingSamplingStatus
    {
        std::uint32_t lastFrameSpp = 0;
        std::uint32_t accumulatedSamples = 0;
    };
}
