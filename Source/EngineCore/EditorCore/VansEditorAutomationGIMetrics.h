#pragma once
#include "../EngineAPILayer/Public/IGIEditorAPI.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <nlohmann/json.hpp>

namespace VansGraphics
{
    // Read-only automation observations through the existing API. No GPU wait,
    // second feedback owner or detailed CPU/GPU profiler is enabled here.
    struct VansEditorAutomationGIMetrics
    {
        uint64_t lastProbe=0,lastConsumer=0,probeSamples=0,consumerSamples=0;
        uint64_t probeGaps=0,consumerGaps=0,identityRegressions=0;
        uint64_t jobs=0,completed=0,reused=0,geometryRays=0,lightingDirections=0;
        uint64_t offscreenPublications=0,geometryResetBatches=0,maximumEligibleAge=0;
        uint32_t probeSupportPolicyVersion=0;
        uint64_t probeSupportRegionSamples=0,probeSupportPolicyMismatches=0;
        uint64_t supportEnvelopeViolations=0,unrequestedPublications=0,primaryOutsideStrictEligibleCount=0;
        uint64_t screenRays=0,screenHits=0,worldFallbacks=0,unknownDirections=0;
        uint64_t anchors=0,pixels=0,fallbackPixels=0,irradianceFallbackPixels=0;
        uint64_t surfaceHistoryRejects=0,sourceHistoryRejects=0;
        std::array<uint64_t,32> cpuEventSourceBatches{},geometryResetSourceCooccurrences{};
        uint64_t queueInputSamples=0,queueInputUnavailableBatches=0,queueInputIdentityMismatchBatches=0;
        uint64_t geometryResetInputSamples=0,geometryResetInputUnavailableBatches=0;
        uint64_t cpuInputWithoutSourceTags=0,cpuInputWithMultipleSourceTags=0;
        uint64_t geometryResetWithoutSourceTags=0,geometryResetWithMultipleSourceTags=0;
        uint64_t observedRetainedGlobalStampChanges=0,queueInputSerialDiscontinuities=0,queueInputSerialGaps=0;
        uint64_t retainedGlobalSourceUnavailableBatches=0;
        uint32_t lastObservedQueueSerial32=0,lastObservedRetainedGlobalStamp=0;
        bool retainedGlobalStampBaselineAvailable=false;
        uint64_t lightDiffSamples=0,lightDiffUnavailableBatches=0,lightDiffIdentityMismatchBatches=0;
        uint64_t lightDiffChangedLights=0,lightDiffRecordOverflow=0,lightDiffLocalActions=0;
        uint64_t lightDiffBothIntensityZero=0,lightDiffFiniteEnergyZero=0,lightDiffNonFinite=0;
        uint64_t lightDiffPresentAdded=0,lightDiffPresentRemoved=0,lightDiffSlotRecordOverflow=0;
        uint64_t lightDiffRawZeroToNonzero=0,lightDiffRawNonzeroToZero=0;
        uint64_t lightDiffEnergyZeroToNonzero=0,lightDiffEnergyNonzeroToZero=0;
        uint64_t lightDiffFirstBackendSerial=0,lightDiffLastBackendSerial=0;
        uint32_t lightDiffFirstQueueSerial32=0,lightDiffLastQueueSerial32=0;
        std::array<uint64_t,3> lightDiffChangedByKind{};
        std::array<uint64_t,GILightDiffGroupCount> lightDiffGroups{};
        std::array<uint32_t,3> lightDiffFirstCounts{},lightDiffLastCounts{};
        struct LightSlotObservation
        {
            bool used=false;
            uint32_t kind=0,compactIndex=0,fieldGroupsUnion=0;
            uint64_t observations=0,bothIntensityZero=0,finiteEnergyZero=0,nonFinite=0;
            uint64_t firstBackendSerial=0,lastBackendSerial=0,lastPreparationRenderSerial=0;
            uint32_t lastQueueSerial32=0;
            std::array<uint32_t,3> lastBeforeLightCounts{},lastAfterLightCounts{};
            VansGILocalLightDiffRecord last;
        };
        std::array<LightSlotObservation,kGILocalLightDiffCapacity> lightDiffSlots{};

        static nlohmann::json LightRecordMetadata(const VansGILocalLightDiffRecord& r)
        {
            return {{"kind",r.kind},{"compactIndex",r.compactIndex},{"fieldGroups",r.fieldGroups},
                {"beforePresent",r.beforePresent},{"afterPresent",r.afterPresent},
                {"beforeAllTrackedFinite",r.beforeFinite},{"afterAllTrackedFinite",r.afterFinite},
                {"beforeIntensity",r.beforeIntensity},{"afterIntensity",r.afterIntensity},
                {"beforeColor",{r.beforeColor.x,r.beforeColor.y,r.beforeColor.z}},
                {"afterColor",{r.afterColor.x,r.afterColor.y,r.afterColor.z}},
                {"beforeEnergy",{r.beforeEnergy.x,r.beforeEnergy.y,r.beforeEnergy.z}},
                {"afterEnergy",{r.afterEnergy.x,r.afterEnergy.y,r.afterEnergy.z}},
                {"cookieContentChange",r.cookieContentChange},{"rectContentChange",r.rectContentChange}};
        }
        void ObserveLocalLightDiff(const VansGIProbeFrameWork& probes)
        {
            const auto& q=probes.queueInput;const auto& d=q.localLightDiff;
            if(!q.available){++lightDiffUnavailableBatches;return;}
            if(!HasMatchingQueueInput(probes) || (d.preparationRenderFrameSerial!=0u &&
                d.preparationRenderFrameSerial!=q.renderFrameSerial))
            {++lightDiffIdentityMismatchBatches;return;}
            if(!d.available){++lightDiffUnavailableBatches;return;}
            if(d.preparationRenderFrameSerial==0u || d.recordCount>d.records.size() ||
                uint64_t(d.recordCount)+d.overflowCount!=d.changedLightCount)
            {++lightDiffIdentityMismatchBatches;return;}
            if(lightDiffSamples++==0u)
            {
                lightDiffFirstBackendSerial=q.renderFrameSerial;lightDiffFirstQueueSerial32=q.queueInputSerial32;
                lightDiffFirstCounts=d.afterLightCounts;
            }
            lightDiffLastBackendSerial=q.renderFrameSerial;lightDiffLastQueueSerial32=q.queueInputSerial32;
            lightDiffLastCounts=d.afterLightCounts;
            lightDiffChangedLights+=d.changedLightCount;lightDiffRecordOverflow+=d.overflowCount;
            lightDiffLocalActions+=d.localActionCalled?1u:0u;
            lightDiffBothIntensityZero+=d.bothIntensityZeroChanged;lightDiffFiniteEnergyZero+=d.finiteBothEnergyZeroChanged;
            lightDiffNonFinite+=d.nonFiniteChanged;lightDiffPresentAdded+=d.presentAdded;lightDiffPresentRemoved+=d.presentRemoved;
            lightDiffRawZeroToNonzero+=d.rawIntensityZeroToNonzero;lightDiffRawNonzeroToZero+=d.rawIntensityNonzeroToZero;
            lightDiffEnergyZeroToNonzero+=d.finiteEnergyZeroToNonzero;lightDiffEnergyNonzeroToZero+=d.finiteEnergyNonzeroToZero;
            for(size_t i=0;i<lightDiffChangedByKind.size();++i)lightDiffChangedByKind[i]+=d.changedLightCounts[i];
            for(size_t i=0;i<lightDiffGroups.size();++i)lightDiffGroups[i]+=d.fieldGroupCounts[i];
            for(uint32_t i=0;i<d.recordCount;++i)
            {
                const auto& r=d.records[i];LightSlotObservation* selected=nullptr;
                for(auto& slot:lightDiffSlots)if(slot.used && slot.kind==r.kind && slot.compactIndex==r.compactIndex)
                {selected=&slot;break;}
                if(!selected)for(auto& slot:lightDiffSlots)if(!slot.used)
                {selected=&slot;slot.used=true;slot.kind=r.kind;slot.compactIndex=r.compactIndex;slot.firstBackendSerial=q.renderFrameSerial;break;}
                if(!selected){++lightDiffSlotRecordOverflow;continue;}
                const bool both=r.beforePresent && r.afterPresent;
                const auto zero=[](glm::vec3 value){return value.x==0.0f && value.y==0.0f && value.z==0.0f;};
                ++selected->observations;selected->fieldGroupsUnion|=r.fieldGroups;
                selected->bothIntensityZero+=both && r.beforeIntensity==0.0f && r.afterIntensity==0.0f?1u:0u;
                selected->finiteEnergyZero+=both && r.beforeFinite && r.afterFinite && zero(r.beforeEnergy) && zero(r.afterEnergy)?1u:0u;
                selected->nonFinite+=(r.beforePresent && !r.beforeFinite) || (r.afterPresent && !r.afterFinite)?1u:0u;
                selected->lastBackendSerial=q.renderFrameSerial;selected->lastQueueSerial32=q.queueInputSerial32;
                selected->lastPreparationRenderSerial=d.preparationRenderFrameSerial;
                selected->lastBeforeLightCounts=d.beforeLightCounts;selected->lastAfterLightCounts=d.afterLightCounts;selected->last=r;
            }
        }

        static bool HasMatchingQueueInput(const VansGIProbeFrameWork& probes)
        {
            const auto& input=probes.queueInput;
            return input.available && input.renderFrameSerial!=0u &&
                input.renderFrameSerial==probes.renderFrameNumber && input.queueInputSerial32!=0u &&
                input.regionCount==probes.regionCount && input.geometryResetMask==probes.geometryResetMask;
        }
        void SetQueueInputBaseline(const VansGIQueueInputWork& input)
        {
            lastObservedQueueSerial32=input.queueInputSerial32;
            lastObservedRetainedGlobalStamp=input.retainedGlobalLightingStamp;
            retainedGlobalStampBaselineAvailable=true;
        }
        void ObserveQueueInput(const VansGIProbeFrameWork& probes)
        {
            const bool reset=probes.geometryResetMask!=0u;
            if(!HasMatchingQueueInput(probes))
            {
                if(probes.queueInput.available)++queueInputIdentityMismatchBatches;
                else ++queueInputUnavailableBatches;
                if(reset)++geometryResetInputUnavailableBatches;
                return;
            }
            const auto& input=probes.queueInput;
            ++queueInputSamples;if(reset)++geometryResetInputSamples;
            const uint32_t mask=input.cpuEventSourceMask;
            const bool noTags=mask==0u,multipleTags=(mask&(mask-1u))!=0u;
            cpuInputWithoutSourceTags+=noTags?1u:0u;cpuInputWithMultipleSourceTags+=multipleTags?1u:0u;
            if(reset)
            {
                geometryResetWithoutSourceTags+=noTags?1u:0u;
                geometryResetWithMultipleSourceTags+=multipleTags?1u:0u;
            }
            for(uint32_t bit=0;bit<32u;++bit)if((mask&(1u<<bit))!=0u)
            {
                ++cpuEventSourceBatches[bit];
                if(reset)++geometryResetSourceCooccurrences[bit];
            }
            retainedGlobalSourceUnavailableBatches+=input.retainedGlobalLightingSourceAvailable?0u:1u;
            if(retainedGlobalStampBaselineAvailable)
            {
                if(input.queueInputSerial32<=lastObservedQueueSerial32)++queueInputSerialDiscontinuities;
                else
                {
                    queueInputSerialGaps+=uint64_t(input.queueInputSerial32)-lastObservedQueueSerial32-1u;
                    observedRetainedGlobalStampChanges+=input.retainedGlobalLightingStamp!=lastObservedRetainedGlobalStamp?1u:0u;
                }
            }
            SetQueueInputBaseline(input);
        }

        void Prime(const VansGIFrameWork& work)
        {
            *this={};
            if(work.probes.available)
            {
                lastProbe=work.probes.renderFrameNumber;
                if(HasMatchingQueueInput(work.probes))SetQueueInputBaseline(work.probes.queueInput);
            }
            if(work.consumers.available)lastConsumer=work.consumers.renderFrameNumber;
        }
        bool NewFrame(uint64_t frame,uint64_t& last,uint64_t& gaps)
        {
            if(frame==last)return false;
            if(last && frame<last){++identityRegressions;last=frame;return false;}
            if(last)gaps+=frame-last-1;
            last=frame;return true;
        }
        void Observe(const VansGIFrameWork& work)
        {
            if(work.probes.available && NewFrame(work.probes.renderFrameNumber,lastProbe,probeGaps))
            {
                ++probeSamples;geometryResetBatches+=work.probes.geometryResetMask!=0u?1u:0u;
                ObserveQueueInput(work.probes);
                ObserveLocalLightDiff(work.probes);
                for(uint32_t i=0;i<work.probes.regionCount;++i)
                {
                    const auto& p=work.probes.regions[i];
                    jobs+=p.probeUpdates;completed+=p.completedProbes;reused+=p.reusedGeometry;
                    geometryRays+=p.primaryRays;lightingDirections+=p.lightingDirections;
                    offscreenPublications+=p.offscreenPublications;
                    if(p.fixedWorld)
                    {
                        if(probeSupportRegionSamples++==0)probeSupportPolicyVersion=p.support.x;
                        if(p.support.x!=2u || p.support.x!=probeSupportPolicyVersion)++probeSupportPolicyMismatches;
                        supportEnvelopeViolations+=p.support.y;unrequestedPublications+=p.support.z;
                        primaryOutsideStrictEligibleCount+=p.support.w;
                    }
                    maximumEligibleAge=std::max(maximumEligibleAge,uint64_t(p.maximumEligibleAge));
                }
            }
            if(work.consumers.available && NewFrame(work.consumers.renderFrameNumber,lastConsumer,consumerGaps))
            {
                ++consumerSamples;const auto& s=work.consumers.ssgi;
                screenRays+=s.tracedRays;screenHits+=s.screenHits;worldFallbacks+=s.worldFallbacks;
                unknownDirections+=s.unknownDirections;anchors+=s.validAnchors;pixels+=s.validPixels;
                fallbackPixels+=s.fallbackPixels;irradianceFallbackPixels+=s.irradianceFallbackPixels;
                surfaceHistoryRejects+=s.surfaceHistoryRejects;sourceHistoryRejects+=s.sourceHistoryRejects;
            }
        }
        nlohmann::json Report() const
        {
            auto lightSlots=nlohmann::json::array();
            for(const auto& slot:lightDiffSlots)if(slot.used)
                lightSlots.push_back({{"kind",slot.kind},{"compactIndex",slot.compactIndex},
                    {"observations",slot.observations},{"fieldGroupsUnion",slot.fieldGroupsUnion},
                    {"bothIntensityExactlyZero",slot.bothIntensityZero},{"finiteBothEnergyExactlyZero",slot.finiteEnergyZero},
                    {"nonFinite",slot.nonFinite},{"firstBackendSerial",slot.firstBackendSerial},
                    {"lastBackendSerial",slot.lastBackendSerial},{"lastQueueInputSerial32",slot.lastQueueSerial32},
                    {"lastPreparationRenderSerial",slot.lastPreparationRenderSerial},
                    {"lastBeforeLightCounts",slot.lastBeforeLightCounts},{"lastAfterLightCounts",slot.lastAfterLightCounts},
                    {"lastRecord",LightRecordMetadata(slot.last)}});
            return {{"scope","Distinct retired GI batches observed during route measurement; sums exclude reported gaps, no GPU waits"},
                {"probeSamples",probeSamples},{"consumerSamples",consumerSamples},
                {"probeFrameGaps",probeGaps},{"consumerFrameGaps",consumerGaps},{"identityRegressions",identityRegressions},
                {"attempted",jobs},{"completed",completed},{"reusedGeometry",reused},
                {"geometryRays",geometryRays},{"lightingDirections",lightingDirections},
                {"offscreenPublications",offscreenPublications},{"geometryResetBatches",geometryResetBatches},
                {"localLightDiff",{
                    {"available",lightDiffSamples>0u},
                    {"scope","Tracker actual hit-path diagnostics frozen with matching retired CPUInput; kind/index address a compact snapshot slot, not a persistent light ID; aggregate fields cover all changed slots, representative records are bounded"},
                    {"producerScope","Field groups describe the matching preparation snapshot; actualLocalActionBatches counts the successful local notification in that preparation, while CPU event source mask can include actions since a previous record"},
                    {"finiteScope","AllTrackedFinite checks stored source parameters and CPU energy, not every shader intermediate; it does not establish zero-work equivalence or permit skipping any query"},
                    {"samples",lightDiffSamples},{"unavailableBatches",lightDiffUnavailableBatches},
                    {"identityMismatchBatches",lightDiffIdentityMismatchBatches},{"actualLocalActionBatches",lightDiffLocalActions},
                    {"changedLights",lightDiffChangedLights},{"changedByKind",lightDiffChangedByKind},
                    {"fieldGroupCounts",lightDiffGroups},{"fieldGroupNames",kGILightDiffGroupNames},
                    {"bothIntensityExactlyZeroChanged",lightDiffBothIntensityZero},{"finiteBothEnergyExactlyZeroChanged",lightDiffFiniteEnergyZero},
                    {"nonFiniteChanged",lightDiffNonFinite},{"presentAdded",lightDiffPresentAdded},{"presentRemoved",lightDiffPresentRemoved},
                    {"rawIntensityZeroToNonzero",lightDiffRawZeroToNonzero},{"rawIntensityNonzeroToZero",lightDiffRawNonzeroToZero},
                    {"finiteEnergyZeroToNonzero",lightDiffEnergyZeroToNonzero},{"finiteEnergyNonzeroToZero",lightDiffEnergyNonzeroToZero},
                    {"perInputRecordOverflow",lightDiffRecordOverflow},{"untrackedSlotRecordOccurrences",lightDiffSlotRecordOverflow},
                    {"firstBackendSerial",lightDiffFirstBackendSerial},{"lastBackendSerial",lightDiffLastBackendSerial},
                    {"firstQueueInputSerial32",lightDiffFirstQueueSerial32},{"lastQueueInputSerial32",lightDiffLastQueueSerial32},
                    {"firstAfterLightCounts",lightDiffFirstCounts},{"lastAfterLightCounts",lightDiffLastCounts},
                    {"representativePolicy","First eight distinct kind/index keys are retained without replacement; each key updates its last matching source record. Producer retains first eight changed slots in compact scan order per input. Both overflow counts are explicit; representatives are not a full event history"},
                    {"kindOrder",{"Point=1","Spot=2","Rect=3"}},{"representativeSlots",std::move(lightSlots)}}},
                {"queueInputDiagnostics",{
                    {"scope","Distinct matching retired probe CPUInput observations; CPU action-source bits and reset-mask cooccurrence are not exclusive causes or per-ray work reasons; common and subtype bits overlap by design"},
                    {"queueInputSamples",queueInputSamples},{"queueInputUnavailableBatches",queueInputUnavailableBatches},
                    {"queueInputIdentityMismatchBatches",queueInputIdentityMismatchBatches},
                    {"geometryResetInputSamples",geometryResetInputSamples},{"geometryResetInputUnavailableBatches",geometryResetInputUnavailableBatches},
                    {"cpuInputWithoutSourceTags",cpuInputWithoutSourceTags},{"cpuInputWithMultipleSourceTags",cpuInputWithMultipleSourceTags},
                    {"geometryResetWithoutSourceTags",geometryResetWithoutSourceTags},{"geometryResetWithMultipleSourceTags",geometryResetWithMultipleSourceTags},
                    {"cpuEventSourceBatchesByBit",cpuEventSourceBatches},{"geometryResetSourceCooccurrencesByBit",geometryResetSourceCooccurrences},
                    {"sourceBitNames",{"TrackerGlobalLighting","LocalLighting","WorldMaterialLighting","SurfaceContentReset","ClothMaterialReset",
                        "WorldGeometryReset","SceneGeometryReset","CancelledFrameReset","TraceSettingsReset","PlacementChange","PlacementGeometryDirty",
                        "HeightPatchGeometryReset","WorldPreparedSourceDelta","WorldResidencyRefresh"}},
                    {"observedRetainedGlobalStampChanges",observedRetainedGlobalStampChanges},
                    {"queueInputSerialDiscontinuities",queueInputSerialDiscontinuities},{"queueInputSerialGaps",queueInputSerialGaps},
                    {"retainedGlobalSourceUnavailableBatches",retainedGlobalSourceUnavailableBatches},
                    {"stampScope","Raw retained stamp differences between successive valid queue inputs in increasing queue-serial order; first sample and non-increasing serial restart the baseline; gaps remain explicit; this is not new CPU event count or proof of GPU effect"}}},
                {"probeSupportPolicyVersion",probeSupportPolicyVersion},{"probeSupportRegionSamples",probeSupportRegionSamples},
                {"probeSupportPolicyMismatches",probeSupportPolicyMismatches},
                {"supportEnvelopeViolations",supportEnvelopeViolations},{"unrequestedPublications",unrequestedPublications},
                {"primaryOutsideStrictEligibleCount",primaryOutsideStrictEligibleCount},
                {"maximumEligibleAge",maximumEligibleAge},{"screenRays",screenRays},{"screenHits",screenHits},
                {"worldFallbacks",worldFallbacks},{"unknownDirections",unknownDirections},
                {"validAnchors",anchors},{"validPixels",pixels},{"fallbackPixels",fallbackPixels},
                {"irradianceFallbackPixels",irradianceFallbackPixels},
                {"surfaceHistoryRejects",surfaceHistoryRejects},{"sourceHistoryRejects",sourceHistoryRejects}};
        }
    };
}
