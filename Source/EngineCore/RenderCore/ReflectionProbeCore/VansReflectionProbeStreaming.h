#pragma once

#include "VansReflectionProbe.h"
#include "VansReflectionProbePageLayout.h"
#include "VansReflectionProbePageUpload.h"

namespace VansGraphics
{
    struct VansRenderViewSnapshot;

    class VansReflectionProbeStreaming
    {
    public:
        using Pages = std::array<std::shared_ptr<VansReflectionProbeStreamPage>, ReflectionProbeMaxTexturePages>;
        VansReflectionProbeStreaming(std::shared_ptr<Vans::VansAsyncIO> io, Vans::VansDirectoryMount mount,
            Vans::VansSceneReflectionProbeConfig config);
        ~VansReflectionProbeStreaming();
        // True when the editor snapshot may need new results or physical byte counts.
        bool Tick(VansReflectionProbePageUpload& upload, const VansRenderViewSnapshot& view, double now,
            const std::vector<VansReflectionProbeDesc>& probes, std::vector<ReflectionProbeBakeResult>& results);
        void SubmitTail(VansReflectionProbePageUpload& upload);
        bool PauseForBake(Vans::VansAssetGuid partition, std::vector<ReflectionProbeBakeResult>& results);
        void ResumeAfterBake(Vans::VansAssetGuid partition, bool invalidated,
            const std::vector<VansReflectionProbeDesc>& probes, std::vector<ReflectionProbeBakeResult>& results);
        const Pages& Published() const;
        uint64_t PhysicalBytes() const;
        uint64_t Publication() const;
        void InvalidateDemand();

    private:
        struct State;
        std::unique_ptr<State> m_State;
    };
}
