#pragma once

#include "VansTransparencyGPU.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace VansGraphics
{
    struct VansTransparencyDepthKey
    {
        std::uint32_t orderedDepth = VANS_TRANSPARENCY_EMPTY_KEY;
        std::uint32_t stableToken = VANS_TRANSPARENCY_EMPTY_KEY;

        bool operator==(const VansTransparencyDepthKey& other) const;
        bool operator<(const VansTransparencyDepthKey& other) const;
    };
    static_assert(sizeof(VansTransparencyDepthKey) == 8);

    std::optional<VansTransparencyDepthKey> VansMakeTransparencyDepthKey(
        float deviceDepth, std::uint32_t stableToken);

    // 三个 Capture Buffer 的逻辑字节，包含查询缓存；不冒充 attachment 或 VMA 总占用。
    struct VansTransparencyQueryCapacity
    {
        std::uint32_t suffixTileCapacity = 0;
        std::uint32_t maximumQueryPrimitives = 0;
        bool viewMediaPrefixes = false;
        std::uint32_t rainKernelSources = 0u;
        std::uint64_t maximumSuffixRecords = 0u;
        // 尚无逐片元测量时为 GPU 地址域上限；测量后收紧为实际 Query 记录总数。
        std::uint64_t maximumQueryRecords = UINT32_MAX;
        bool operator==(const VansTransparencyQueryCapacity& other) const
        { return suffixTileCapacity == other.suffixTileCapacity && maximumQueryPrimitives == other.maximumQueryPrimitives &&
            viewMediaPrefixes == other.viewMediaPrefixes && rainKernelSources == other.rainKernelSources &&
            maximumSuffixRecords == other.maximumSuffixRecords && maximumQueryRecords == other.maximumQueryRecords; }
    };

    struct VansTransparencyCaptureLayout
    {
        std::uint64_t tileCount = 0;
        std::uint64_t activePixelCapacity = 0;
        std::uint64_t tilePageTableBytes = 0;
        std::uint64_t activeTileListBytes = 0;
        std::uint64_t frontKeyBytes = 0;
        std::uint64_t frontRecordBytes = 0;
        std::uint64_t protectedKeyBytes = 0;
        std::uint64_t protectedRecordBytes = 0;
        std::uint64_t metadataBytes = 0;
        std::uint64_t keyBytes = 0;
        std::uint64_t recordBytes = 0;
        std::uint64_t protectedCountOffsetWords = 0;
        std::uint64_t scanScratchOffsetWords = 0;
        std::uint64_t scanScratchWordCount = 0;
        std::uint64_t peelCursorOffsetWords = 0;
        std::uint64_t peelCursorWordCount = 0;
        std::uint64_t resolveStateOffsetWords = 0;
        std::uint64_t resolveStateWordCount = 0;
        std::uint64_t captureMetadataBytes = 0;
        std::uint64_t queryPayloadOffsetWords = 0;
        std::uint64_t queryPayloadWordCount = 0;
        std::uint64_t suffixPageTableOffsetWords = 0;
        std::uint64_t suffixPixelCapacity = 0;
        bool residentQueries = false;
        std::uint64_t suffixHeadOffsetWords = 0;
        std::uint64_t suffixHeadWordCount = 0;
        std::uint64_t suffixOffsetWords = 0;
        std::uint64_t suffixEntryCount = 0;
        std::uint64_t mediaPrefixOffsetWords = 0;
        std::uint64_t mediaStatusOffsetWords = 0;
        std::uint64_t rainParametersOffsetWords = 0;
        std::uint64_t rainStreakKeyOffset = 0;
        std::uint64_t rainStreakKeyBytes = 0;
        std::uint64_t rainHeadOffsetWords = 0;
        std::uint64_t rainStateOffsetWords = 0;
        std::uint64_t rainNodeOffsetWords = 0;
        std::uint64_t rainNodeCapacity = 0;
        std::uint64_t rainScratchWordCount = 0;
        std::uint64_t rainInverseNodeCapacity = 0;
        std::uint64_t rainPrefixOffsetWords = 0;
        // Graphics 队列内顺序复用的三块 GPU 工作区，不含逐槽回读。
        std::uint64_t workspaceBytes = 0;
    };

    std::optional<VansTransparencyCaptureLayout> VansBuildTransparencyCaptureLayout(
        std::uint32_t width, std::uint32_t height,
        std::uint32_t activeTileCapacity, std::uint32_t protectedRecordCapacity,
        std::uint32_t frameSlotCount, std::uint64_t maximumStorageBufferRange,
        std::uint64_t captureBudgetBytes, std::string& error, bool depthPeeling = false, VansTransparencyQueryCapacity queries = {},
        bool residentQueries = false);

    // 物理预留与本帧逻辑需求分离；预算记录创建约束，复用还须核对当前实际字节。
    struct VansTransparencyCaptureRequest
    {
        std::uint32_t width = 0, height = 0;
        std::uint32_t activeTileCapacity = 0, protectedRecordCapacity = 0;
        std::uint32_t frameSlotCount = 1;
        std::uint64_t captureBudgetBytes = 0;
        bool depthPeeling = false;
        VansTransparencyQueryCapacity queries;
        bool residentQueries = false;
        bool operator==(const VansTransparencyCaptureRequest& other) const
        {
            return width==other.width && height==other.height && activeTileCapacity==other.activeTileCapacity &&
                protectedRecordCapacity==other.protectedRecordCapacity && frameSlotCount==other.frameSlotCount &&
                captureBudgetBytes==other.captureBudgetBytes && depthPeeling==other.depthPeeling &&
                queries==other.queries && residentQueries==other.residentQueries;
        }
    };

    struct VansTransparencyCaptureWindow
    {
        std::uint32_t x, y, width, height;
        std::uint32_t primitiveBound = 0;
        std::uint32_t peelPassCount = 1;
        bool operator==(const VansTransparencyCaptureWindow& other) const
        { return x == other.x && y == other.y && width == other.width && height == other.height &&
            primitiveBound == other.primitiveBound && peelPassCount == other.peelPassCount; }
    };

    struct VansTransparencyCaptureFootprint
    {
        std::uint32_t x, y, width, height, primitiveCount;
        bool radianceQueries = false;
        bool operator==(const VansTransparencyCaptureFootprint& other) const
        { return x == other.x && y == other.y && width == other.width && height == other.height && primitiveCount == other.primitiveCount && radianceQueries == other.radianceQueries; }
    };

    struct VansTransparencyCaptureMeasurement
    {
        std::uint32_t width=0u,height=0u,frameSlot=0u,primitiveCount=0u;
        std::uint64_t frameNumber=0u;
        // 当前冻结提交的实际计数；活动 tile 严格升序，每页保留 16×16 计数，边界 padding 为零。
        std::vector<std::uint32_t> activeTiles,pixelCounts,queryTileCounts;
    };
    struct VansTransparencyWindowPages
    {
        std::vector<std::uint32_t> pages, activeTiles;
        std::uint64_t records = 0u;
    };
    struct VansTransparencyMeasurementLayout
    {
        std::uint32_t tileColumns=0u,tileCount=0u,pixelCapacity=0u;
        std::uint32_t statisticsOffset=0u,countOffset=0u,queryTileOffset=0u,identityOffset=0u,indirectOffset=0u,admissionOffset=0u;
        std::uint64_t metadataBytes=0u,readbackBytes=0u,totalBytes=0u;
    };
    std::optional<VansTransparencyMeasurementLayout> VansBuildTransparencyMeasurementLayout(
        std::uint32_t width,std::uint32_t height,std::uint64_t maximumStorageBufferRange,
        std::uint64_t budgetBytes,std::string& error);

    class VansTransparencyCoverageIndex;
    class VansTransparencyMeasuredCoverage;

    // Immutable, checked geometry workload. Unknown bounds are represented by a
    // full-view footprint. Canonical {0,0,0,0} means proven clipped geometry;
    // it contributes global primitive identities but no raster coverage.
    class VansTransparencyCaptureWorkload
    {
    public:
        static std::optional<VansTransparencyCaptureWorkload> Build(std::uint32_t width, std::uint32_t height,
            std::vector<VansTransparencyCaptureFootprint> footprints, std::string& error, bool viewMediaPrefixes = false,
            bool hairMediaLighting = false, std::uint32_t rainKernelSources = 0u,
            const VansTransparencyCaptureWorkload* previous = nullptr,
            std::uint64_t producerMotionBytesPerSlot = 0u);
        std::uint64_t ProducerMotionBytesPerSlot() const { return m_ProducerMotionBytesPerSlot; }
        std::optional<VansTransparencyCaptureWorkload> WithMeasurement(VansTransparencyCaptureMeasurement measurement,
            std::uint64_t frameNumber,std::uint32_t frameSlot,std::string& error) const;
        bool HasMeasuredCoverage() const{return bool(m_MeasuredCoverage);}
        std::uint32_t ActiveTileCount(const VansTransparencyCaptureWindow& region) const;
        std::optional<VansTransparencyWindowPages> MeasuredWindowPages(const VansTransparencyCaptureWindow& region,
            std::uint32_t activeTileCapacity,std::string& error) const;
        std::uint32_t Width() const { return m_Width; }
        std::uint32_t Height() const { return m_Height; }
        std::uint32_t PrimitiveCount() const { return m_PrimitiveCount; }
        bool HasRasterCoverage() const { return !m_Footprints.empty(); }
        std::uint32_t MaximumPixelPrimitiveCount() const { return m_MaximumPixelPrimitiveCount; }
        std::uint64_t RecordCountUpperBound() const { return m_RecordCountUpperBound; }
        std::uint64_t ProtectedRecordCountUpperBound() const { return m_ProtectedRecordCountUpperBound; }
        bool RequiresRadianceQueries() const { return m_QueryCapacity.suffixTileCapacity != 0; }
        bool RequiresHairMediaLighting() const { return m_HairMediaLighting; }
        const VansTransparencyQueryCapacity& QueryCapacity() const { return m_QueryCapacity; }
        std::vector<std::uint32_t> SuffixPages() const;
        const std::vector<VansTransparencyCaptureFootprint>& Footprints() const { return m_Footprints; }
        VansTransparencyCaptureWindow Coverage() const;
        // 用原始 primitive 身份查询当前保守覆盖；已裁掉的身份仍占据原 token 区间。
        std::optional<VansTransparencyCaptureWindow> PrimitiveCoverage(
            std::uint32_t firstPrimitive, std::uint32_t primitiveCount) const;
        bool operator==(const VansTransparencyCaptureWorkload& other) const;
    private:
        std::shared_ptr<const VansTransparencyCoverageIndex> m_CoverageIndex;
        std::shared_ptr<const VansTransparencyMeasuredCoverage> m_MeasuredCoverage;
        std::uint32_t m_Width = 0, m_Height = 0, m_PrimitiveCount = 0, m_MaximumPixelPrimitiveCount = 0;
        std::uint64_t m_RecordCountUpperBound = 0, m_ProtectedRecordCountUpperBound = 0;
        std::vector<VansTransparencyCaptureFootprint> m_Footprints;
        std::vector<std::uint32_t> m_FootprintFirstPrimitives;
        VansTransparencyQueryCapacity m_QueryCapacity;
        bool m_HairMediaLighting = false;
        std::uint64_t m_ProducerMotionBytesPerSlot=0u;
        std::vector<std::uint32_t> m_SuffixPages;
    };

    // Partition independent screen work, such as Rain background evaluation,
    // into rectangles that fit the scratch capacity and recording limit.
    std::optional<std::vector<VansTransparencyCaptureWindow>> VansBuildTransparencyCaptureWindows(
        std::uint32_t width, std::uint32_t height, std::uint32_t activeTileCapacity,
        std::uint32_t protectedRecordCapacity, std::uint32_t primitiveCount,
        std::uint32_t maximumBatchCount, std::string& error);

    // Reserve a bounded physical workspace before recording. GPU admission
    // selects whole measured tiles within the resulting capacities.
    std::optional<VansTransparencyCaptureRequest> VansChooseBoundedTransparencyWorkspace(
        const VansTransparencyCaptureWorkload& workload, std::uint32_t frameSlotCount,
        std::uint64_t maximumStorageBufferRange, std::uint64_t budgetBytes, std::string& error);
}
