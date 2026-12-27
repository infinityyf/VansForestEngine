#pragma once
#include "VansPathTracingConfig.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
struct VkDescriptorImageInfo;
namespace VansGraphics
{
class VansVKDevice;
class VansVKCommandBuffer;
class VansVKImage;
class VansVKBuffer;
class VansScene;
struct VansRenderSceneFrameSnapshot;
struct VansCameraDataGPU;
struct VansTemporalJitter;
struct VansFrameSubmitNode;
// 借用已发布的场景资产和静态 AS，独立持有 PT 补充几何、动态 AS、帧槽与历史。
class VansPathTracer final
{
public:
    static bool ConfigureAtIdle(std::unique_ptr<VansPathTracer>& active, VansVKDevice& device,
        VansScene& scene, const VansPathTracingConfig& config, std::string& error, bool debugPreviews = false,
        const VansRenderSceneFrameSnapshot* prepared = nullptr);
    ~VansPathTracer();
    bool MatchesGeometry(const VansScene& scene) const;
    bool Record(VansVKCommandBuffer& command, std::uint32_t slot,
        const VansRenderSceneFrameSnapshot& scene, const VansCameraDataGPU& camera, const VansTemporalJitter* jitter,
        const std::vector<VkDescriptorImageInfo>& cookies, VansVKImage& output, bool resetHistory, std::string& error,
        VansVKImage* material = nullptr, VansVKImage* positionDepth = nullptr);
    class VansPathGBuffer* GBuffer() const;
    void RecordParticles(VansVKCommandBuffer& command);
    struct ReconstructionGuides
    {
        VansVKImage &diffuse, &specular, &normalRoughness, &hitDistance;
    };
    ReconstructionGuides GetReconstructionGuides() const;
    void ResolveRecordedFrame(bool submitted, bool executed, bool graphicsQueued);
    void ResolveRecordedFrame(bool submitted, bool executed) { ResolveRecordedFrame(submitted, executed, submitted && executed); }
    VansPathTracingSamplingStatus Statistics() const;
    const char* SHaRCFailure() const;
    const char* NRCFailure() const;
    void AppendFrameResources(VansFrameSubmitNode& node, std::uint32_t slot) const;
    struct DiagnosticViews
    {
        const VansVKBuffer& accumulation;
        VansVKImage& normalDepth;
        VansVKImage& albedoRoughness;
        const VansVKBuffer* directHistory;
        const VansVKBuffer* indirectHistory = nullptr;
        VansVKImage* split[4]{}; // noisy diffuse/specular, filtered diffuse/specular
        VansVKImage* motion = nullptr;
        VansVKImage* cameraFog = nullptr;
        VansVKImage* direct = nullptr;
        VansVKImage* indirect = nullptr;
        const VansVKBuffer* sharcCounters = nullptr;
        std::uint64_t sharcBytes = 0;
    };
    DiagnosticViews GetDiagnosticViews() const;
private:
    VansPathTracer();
    struct State;
    std::unique_ptr<State> m_State;
};
}
