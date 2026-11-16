#pragma once
#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace VansGraphics
{
    // 仅 CPU 诊断值；不进入任何 GPU 布局，index 是本份紧凑快照下标而非持久灯 ID。
    inline constexpr uint32_t kGILocalLightDiffCapacity=8;
    enum VansGILocalLightDiffGroup : uint32_t
    {
        GILightDiffPresence=0, GILightDiffPosition, GILightDiffOrientation,
        GILightDiffEmissionParameters, GILightDiffShape, GILightDiffDiscreteOptics,
        GILightDiffCookieActivation, GILightDiffCookieMatrix, GILightDiffCookieParameters,
        GILightDiffCookieContent, GILightDiffRectContent, GILightDiffUnclassifiedSignature,
        GILightDiffGroupCount
    };
    static_assert(GILightDiffGroupCount<32u);
    inline constexpr std::array<const char*,GILightDiffGroupCount> kGILightDiffGroupNames{
        "Presence","Position","Orientation","EmissionParameters","Shape","DiscreteOptics",
        "CookieActivation","CookieMatrix","CookieParameters","CookieContent","RectContent","UnclassifiedSignature"};
    struct VansGILocalLightDiffRecord
    {
        uint32_t kind=0,compactIndex=0,fieldGroups=0;
        bool beforePresent=false,afterPresent=false,beforeFinite=false,afterFinite=false;
        float beforeIntensity=0,afterIntensity=0,cookieContentChange=0,rectContentChange=0;
        glm::vec3 beforeColor{},afterColor{},beforeEnergy{},afterEnergy{};
    };
    struct VansGILocalLightDiffWork
    {
        bool available=false,localActionCalled=false,globalChangeDetected=false,localBoundsReported=false;
        uint64_t preparationRenderFrameSerial=0;
        float trackerChangeAmount=0;
        uint32_t changedLightCount=0,recordCount=0,overflowCount=0;
        uint32_t bothIntensityZeroChanged=0,finiteBothEnergyZeroChanged=0,nonFiniteChanged=0;
        uint32_t presentAdded=0,presentRemoved=0;
        uint32_t rawIntensityZeroToNonzero=0,rawIntensityNonzeroToZero=0;
        uint32_t finiteEnergyZeroToNonzero=0,finiteEnergyNonzeroToZero=0;
        std::array<uint32_t,3> beforeLightCounts{},afterLightCounts{},changedLightCounts{};
        std::array<uint32_t,GILightDiffGroupCount> fieldGroupCounts{};
        std::array<VansGILocalLightDiffRecord,kGILocalLightDiffCapacity> records{};
    };
}
