#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "VansRenderPass.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansFramePassSelection.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../AtmosphereCore/VansAtmosphereSystem.h"
#include "../AtmosphereCore/VansNearMediaSystem.h"
#include "../CloudCore/VansVolumetricCloudSystem.h"
#include "../WeatherCore/VansRainRenderSystem.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
struct VansTransparencyFrozenFrame
{
    std::uint64_t frameNumber=0u;
    std::uint32_t frameSlot=0u;
    VansScene::VansTransparencyCaptureSubmission submission;
};
namespace
{
    bool TemporalOutputsNeeded(const VansTransparencyConfig& config,const VansTransparencyCaptureWorkload& workload,
        VansUpscalerBackend backend)
    {
        return config.enabled && workload.HasRasterCoverage() &&
            (backend==VansUpscalerBackend::FSR || backend==VansUpscalerBackend::DLSS);
    }
    std::uint64_t CaptureBufferBudget(std::uint32_t width,std::uint32_t height,std::uint32_t slots,
        std::uint64_t total,bool temporalOutputs,std::uint64_t producerBytesPerSlot)
    {
        if(!slots || producerBytesPerSlot>=total/slots)
            throw std::runtime_error("Transparency motion producers exhaust the complete all-slot budget");
        total-=producerBytesPerSlot*slots;
        if(!temporalOutputs) return total;
        const std::uint64_t pixels=std::uint64_t(width)*height;
        if(!slots || pixels>=total/slots/VANS_TRANSPARENCY_TEMPORAL_OUTPUT_BYTES_PER_PIXEL)
            throw std::runtime_error("Transparency temporal outputs exhaust the complete all-slot budget");
        return total-pixels*slots*VANS_TRANSPARENCY_TEMPORAL_OUTPUT_BYTES_PER_PIXEL;
    }

    void CaptureBarrier(VansVKCommandBuffer& command)
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier}, {}, {});
    }

    // 计数和采集使用同一份冻结提交，确保两阶段的片元输入一致。
    auto MakeCaptureDraw(VansScene& scene,
        VansRenderPassManager* passes,VansVKRenderPass& capturePass,VansVKCommandBuffer& command,GlobalStateData& state,
        std::shared_ptr<const VansTransparencyFrozenFrame> submission,std::uint32_t target,bool requiresLocalRadiance)
    {
        if(!submission)throw std::runtime_error("Transparency Capture has no measured frozen submission");
        return [&scene,passes,&capturePass,&command,&state,submission=std::move(submission),target,requiresLocalRadiance]
            (const VansTransparencyCaptureWindow& region, bool profileRawDraws)
        {
            passes->BeginRenderPass(capturePass, command, state,
                static_cast<int>(target));
            const VkRect2D window{{static_cast<std::int32_t>(region.x),static_cast<std::int32_t>(region.y)},{region.width,region.height}};
            command.SetScissor(0u, {window});
            std::string error;
            if (!scene.RecordTransparencyCaptureSubmission(command, state, submission->submission, region,requiresLocalRadiance,error,profileRawDraws))
            {
                passes->EndRenderPass(command, state);
                throw std::runtime_error(error);
            }
            passes->EndRenderPass(command, state);
            CaptureBarrier(command);
        };
    }
    auto MakeCaptureDispatch(VansVKDevice& device,VansScene& scene,VansVKCommandBuffer& command)
    {
        return [&device,&scene,&command](const char* name, const void* parameters, std::uint32_t bytes, std::uint32_t groups)
        {
            auto* shader = VansShaderManager::Get().FindComputeShader(name);
            if (!shader) throw std::runtime_error(std::string("Missing transparency compute program: ")+name);
            const auto limits = device.GetDeviceProperties().limits;
            const auto x = std::min(groups, limits.maxComputeWorkGroupCount[0]);
            const auto y = (groups+x-1u)/x;
            if (y > limits.maxComputeWorkGroupCount[1]) throw std::runtime_error("Transparency dispatch exceeds device limits");
            command.EnsureComputeShader(*shader, {scene.GetGlobalDescriptorSetLayout()});
            command.DispatchCompute(*shader, x, y, 1u, {scene.GetGlobalDescriptorSet()}, parameters, bytes);
            CaptureBarrier(command);
        };
    }
    template<class Draw>
    void RecordCaptureWindow(VansVKDevice& device,VansScene& scene,VansTransparencyCaptureResources& capture,
        std::uint32_t slot,VansVKCommandBuffer& command,const VansTransparencyCaptureWindow& region,
        Draw& draw,bool timeRawCapture=false,bool profileClassesAvailable=false)
    {
        auto frame=*capture.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        auto dispatch=MakeCaptureDispatch(device,scene,command);
        const bool profileRawDraws=timeRawCapture && profileClassesAvailable &&
            VansScene::IsRawCaptureDrawProfilingEnabled();
        // The four diagnostic draw spans replace the four original raw fine scopes.
        const auto timingCommand=timeRawCapture && !profileRawDraws && Vans::VansGpuProfiler::Get().IsFrameCaptureActive()
            ?command.GetVKCommandBuffer():VK_NULL_HANDLE;
        {
            VANS_GPU_SCOPE(timingCommand,"Transparency.RawCapture.Clear");
            if (!capture.RecordClear(slot,command,true) ||
                !capture.RecordParameters(slot,VANS_TRANSPARENCY_MODE_CAPTURE,0u,command))
                throw std::runtime_error("Transparency packed capture initialization failed");
        }

        const auto& groupLimits = device.GetDeviceProperties().limits.maxComputeWorkGroupCount;
        auto window = capture.GetMeasuredWindowParameters(region, groupLimits[0], groupLimits[1], true, true);
        if (!window) throw std::runtime_error("Transparency capture window lost its measured input");
        constexpr auto tileSize = VANS_TRANSPARENCY_TILE_SIZE;
        const auto columns = (region.x + region.width - 1u) / tileSize - region.x / tileSize + 1u;
        const auto rows = (region.y + region.height - 1u) / tileSize - region.y / tileSize + 1u;
        {
            VANS_GPU_SCOPE(timingCommand,"Transparency.RawCapture.PrepareScan");
            window->operation = VANS_TRANSPARENCY_WINDOW_BUDGET_TILES;
            dispatch("TransparencyPrepareMeasuredWindow", &*window, sizeof(*window), columns * rows);
            window->operation = VANS_TRANSPARENCY_WINDOW_CHOOSE_TILES;
            dispatch("TransparencyPrepareMeasuredWindow", &*window, sizeof(*window), 1u);
            window->operation = VANS_TRANSPARENCY_WINDOW_PREPARE;
            dispatch("TransparencyPrepareMeasuredWindow", &*window, sizeof(*window), columns * rows);

            VkMemoryBarrier indirectAccess{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            indirectAccess.srcAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            indirectAccess.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                {indirectAccess});
            window->operation = VANS_TRANSPARENCY_WINDOW_DISPATCH;
            dispatch("TransparencyPrepareMeasuredWindow", &*window, sizeof(*window), 1u);
            indirectAccess.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            indirectAccess.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                {indirectAccess});

        }
        {
            VANS_GPU_SCOPE(timingCommand,"Transparency.RawCapture.Draw");
            draw(region, profileRawDraws);
        }
        const auto indirectBuffer = capture.GetMeasurementBuffer()->GetNativeBuffer();
        const auto indirectOffset = VkDeviceSize(window->indirectOffset) * sizeof(std::uint32_t);
        {
            VANS_GPU_SCOPE(timingCommand,"Transparency.RawCapture.Sort");
            auto* sort = VansShaderManager::Get().FindComputeShader("TransparencySort");
            if (!sort) throw std::runtime_error("Missing transparency sort program");
            command.EnsureComputeShader(*sort, {scene.GetGlobalDescriptorSetLayout()});
            frame.rank = VANS_TRANSPARENCY_PACKED_RESOLVE_BIT;
            command.DispatchComputeIndirect(*sort, indirectBuffer, indirectOffset,
                {scene.GetGlobalDescriptorSet()}, &frame, sizeof(frame));
            CaptureBarrier(command);
        }
    }

}

bool VansVKDevice::ValidateTransparencyConfig(const VansTransparencyConfig& config, std::string& error) const
{
    error.clear();
    if (config.captureBudgetMiB == 0u)
    { error = "Transparency capture budget must be positive"; return false; }
    if (config.enabled && (!IsInitialized() || m_DeviceFeatures2.features.fragmentStoresAndAtomics != VK_TRUE ||
        m_DeviceFeatures2.features.geometryShader != VK_TRUE))
    { error = "Transparency capture requires fragment stores/atomics and primitive identities"; return false; }
    return true;
}

bool VansVKDevice::ApplyTransparencyConfigAtSafePoint(const VansTransparencyConfig& config, std::string& error)
{
    if (!ValidateTransparencySceneBudget(config,m_RenderWidth,m_RenderHeight,GetEffectiveFramesInFlight(),error))
        return false;
    if (config.enabled == m_TransparencyConfig.enabled && config.captureBudgetMiB == m_TransparencyConfig.captureBudgetMiB) return true;
    if (m_TransparencyCapture.GetLayout() && m_TransparencyCapture.GetLayout()->workspaceBytes)
    {
        if (!RetireSubmittedFrame()) { error = "Cannot retire transparency readers before reconfiguration"; return false; }
    }
    if (!WaitForDevice())
    { error="Cannot wait for transparency readers before reconfiguration";return false; }
    ReleaseTransparencyCaptureResources();
    m_TransparencyConfig = config;
    return true;
}

bool VansVKDevice::ValidateTransparencySceneBudget(const VansTransparencyConfig& config,
    std::uint32_t width,std::uint32_t height,std::uint32_t slots,
    std::string& error)
{
    if (!ValidateTransparencyConfig(config,error)) return false;
    if (!config.enabled || !m_CurrentRenderSceneSnapshot.sceneReady) return true;
    try
    {
        VansTransparencyCaptureWorkload workload;
        if (!QueryTransparencySceneInput(width,height,workload,error)) return false;
        if (!workload.HasRasterCoverage() && !workload.QueryCapacity().rainKernelSources) return true;
        const auto available=CaptureBufferBudget(width,height,slots,std::uint64_t(config.captureBudgetMiB)*1024u*1024u,
            TemporalOutputsNeeded(config,workload,m_UpscalerManager.GetEffectiveConfig().backend),workload.ProducerMotionBytesPerSlot());
        const auto range = GetDeviceProperties().limits.maxStorageBufferRange;
        const auto measurement = VansBuildTransparencyMeasurementLayout(width, height, range, available, error);
        return measurement && VansChooseBoundedTransparencyWorkspace(workload, slots, range, available - measurement->totalBytes, error).has_value();
    }
    catch (const std::exception& failure) { error=failure.what();return false; }
}

bool VansVKDevice::QueryTransparencySceneInput(std::uint32_t width,std::uint32_t height,
    VansTransparencyCaptureWorkload& workload, std::string& error)
{
    error.clear();
    if (!m_Scene) { workload = {}; return true; }
    return m_Scene->QueryTransparencyCaptureInput(width, height, workload, error);
}

bool VansVKDevice::EnsureTransparencyResolveDescriptors(std::string& error)
{
    if (m_TransparencyResolveLayout) return true;
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    VkDescriptorSetLayout candidateLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> candidateSets;
    if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_SceneMediaResolve(candidateLayout,candidateSets,
        2u*VansCommandRecordingConfig::MaximumFramesInFlight))
    {
        if (!candidateSets.empty()) descriptors->DestroyDescriptorSet(candidateSets);
        if (candidateLayout) descriptors->ReleaseDescriptorSetLayout(candidateLayout);
        error = "Cannot create transparency resolve descriptors";
        return false;
    }
    m_TransparencyResolveLayout = candidateLayout;
    const auto half = candidateSets.begin()+VansCommandRecordingConfig::MaximumFramesInFlight;
    m_TransparencyResolveSets.assign(candidateSets.begin(),half);
    m_SceneMediaBackgroundSets.assign(half,candidateSets.end());
    return true;
}

void VansVKDevice::DestroyTransparencyResolveDescriptors()
{
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    if (!m_TransparencyResolveSets.empty()) descriptors->DestroyDescriptorSet(m_TransparencyResolveSets);
    if (!m_SceneMediaBackgroundSets.empty()) descriptors->DestroyDescriptorSet(m_SceneMediaBackgroundSets);
    if (m_TransparencyResolveLayout) descriptors->ReleaseDescriptorSetLayout(m_TransparencyResolveLayout);
    if(!m_TemporalSurfaceOutputSets.empty()) descriptors->DestroyDescriptorSet(m_TemporalSurfaceOutputSets);
    if(m_TemporalSurfaceOutputLayout) descriptors->ReleaseDescriptorSetLayout(m_TemporalSurfaceOutputLayout);
    if(!m_TemporalMaskMergeSets.empty()) descriptors->DestroyDescriptorSet(m_TemporalMaskMergeSets);
    if(m_TemporalMaskMergeLayout) descriptors->ReleaseDescriptorSetLayout(m_TemporalMaskMergeLayout);

    m_TransparencyResolveViews.fill(VK_NULL_HANDLE);
    m_TransparencyHairResolveViews.fill(VK_NULL_HANDLE);
}

void VansVKDevice::PrepareSceneMediaBackgroundResources(VansRenderPassManager* passes)
{
    if (!m_Scene || !passes) return;
    auto* atmosphere = m_Scene->GetAtmosphereSystem();
    if (!atmosphere || !atmosphere->IsInitialized()) return;
    std::string error;
    if (!EnsureTransparencyResolveDescriptors(error)) throw std::runtime_error(error);
    const auto slot = GetFrameResourceSlot();
    const auto targets = passes->GetRawOpaqueSceneColorTargetCount();
    if (!targets) throw std::runtime_error("Scene media resolve requires its raw background target");
    auto& raw = passes->GetRawOpaqueSceneColor(std::min(slot,targets-1u));
    auto& depth = passes->GetDepth(GetCurrentGBufferTargetSlot());
    auto& color = passes->GetColor();
    auto& waterNormal = passes->GetWaterGBufNormal();
    auto& waterPosition = passes->GetWaterGBufLinearDepth();
    const auto clear = atmosphere->GetClearAerialScatteringDescriptor();
    const std::array<VkDescriptorImageInfo,6> images{{
        {raw.GetSampler(),raw.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {depth.GetSampler(),depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        {color.GetSampler(),color.GetImageView(),VK_IMAGE_LAYOUT_GENERAL},
        {waterNormal.GetSampler(),waterNormal.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {waterPosition.GetSampler(),waterPosition.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},clear}};
    constexpr std::array<std::uint32_t,6> bindings{{SCENE_MEDIA_BINDING_RAW_BACKGROUND,SCENE_MEDIA_BINDING_DEPTH,
        SCENE_MEDIA_BINDING_BACKGROUND_COLOR,SCENE_MEDIA_BINDING_WATER_NORMAL,
        SCENE_MEDIA_BINDING_WATER_POSITION_DEPTH,SCENE_MEDIA_BINDING_CLEAR_AERIAL}};
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    for (std::size_t i=0;i<images.size();++i)
        descriptors->WriteImageDescriptor(m_SceneMediaBackgroundSets.at(slot),bindings[i],
            i == 2u ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{images[i]});
    auto& background=passes->GetViewBackground(std::min(slot,passes->GetSceneColorSnapshotTargetCount()-1u));
    descriptors->WriteImageDescriptor(m_TransparencyResolveSets.at(slot),SCENE_MEDIA_BINDING_VIEW_BACKGROUND,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{background.GetSampler(),background.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->CommitDescriptorUpdates();
    m_SceneMediaBackgroundResources = {{raw.GetImage(),depth.GetImage(),color.GetImage(),waterNormal.GetImage(),
        waterPosition.GetImage(),atmosphere->GetResourceImages().aerialClearScattering}};
}

void VansVKDevice::RecordSceneMediaBackground(VansRenderPassManager* passes,VansVKCommandBuffer& command)
{
    if (!m_Scene || !passes) return;
    auto* atmosphere = m_Scene->GetAtmosphereSystem();
    if (!atmosphere || !atmosphere->IsViewMediaReady()) return;
    auto* shader = VansShaderManager::Get().FindComputeShader("SceneMediaBackgroundResolve");
    if (!shader || m_SceneMediaBackgroundSets.empty() || m_SceneMediaBackgroundResources[2] == VK_NULL_HANDLE)
        throw std::runtime_error("Scene media background resolve resources are unavailable");
    auto& color = passes->GetColor();
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = color.GetImageLayout();
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcAccessMask = barrier.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0u : VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = color.GetImage(); barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{},{},{barrier});
    color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
    command.EnsureComputeShader(*shader,{m_Scene->GetGlobalDescriptorSetLayout(),m_TransparencyResolveLayout});
    command.DispatchCompute(*shader,(m_RenderWidth+7u)/8u,(m_RenderHeight+7u)/8u,1u,
        {m_Scene->GetGlobalDescriptorSet(),m_SceneMediaBackgroundSets.at(GetFrameResourceSlot())});
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,{},{},{barrier});
    color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m_SceneMediaBackgroundRecorded = true;
}

bool VansVKDevice::PrepareTransparencyFrameResources(VansRenderPassManager* passes,std::string& error)
{
    error.clear();
    m_TransparencyFrameActive = false;
    m_SceneColorSnapshotPublications = {};
    const auto previousInputs=m_TransparencyFrozenFrame ? m_TransparencyFrozenFrame->submission.workload : m_TransparencyCaptureWorkload;
    m_TransparencyFrozenFrame.reset();
    m_TemporalSurfaceOutputsRecorded=false;
    m_TransparencyRawCaptureRecorded = false;
    m_TransparencyFrameRecorded = false;
    m_TransparencyRainRecorded = false;
    m_TransparencyParticleUpload = VK_NULL_HANDLE;
    m_TransparencyOpaqueInput = VK_NULL_HANDLE;
    m_TransparencyHairInput = VK_NULL_HANDLE;
    m_TransparencyCloudInputsReady = false;
    m_SceneMediaBackgroundRecorded = false;
    m_SceneMediaBackgroundResources.fill(VK_NULL_HANDLE);
    PrepareSceneMediaBackgroundResources(passes);
    const auto retireTemporalTargets=[&]()
    {
        if(passes && passes->GetTemporalSurfaceTargetCount())
        {
            if(!WaitForDevice()) throw std::runtime_error("Cannot retire unused temporal surface targets");
            passes->DestroyTemporalSurfaceTargetsAtIdle();
        }
    };

    if (!m_TransparencyConfig.enabled || Detail::IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
    {
        m_TransparencyCaptureWorkload = {};
        m_TransparencyCaptureRegion.reset();
        m_TransparencyRainBackgroundWindows.clear();
        if(passes && passes->GetTemporalSurfaceTargetCount())
        {
            if(!WaitForDevice()) { error="Cannot retire unused temporal surface targets";return false; }
            passes->DestroyTemporalSurfaceTargetsAtIdle();
        }
        return true;
    }
    VansTransparencyCaptureWorkload workload;
    try
    {
        workload=previousInputs;
        if(!QueryTransparencySceneInput(m_RenderWidth,m_RenderHeight,workload,error))return false;
        if(!workload.HasRasterCoverage() && !workload.QueryCapacity().rainKernelSources)
        {
            m_TransparencyCaptureWorkload = {};
            m_TransparencyCaptureRegion.reset();
            m_TransparencyRainBackgroundWindows.clear();
            retireTemporalTargets();return true;
        }
        const bool temporal=TemporalOutputsNeeded(m_TransparencyConfig,workload,m_UpscalerManager.GetEffectiveConfig().backend);
        const auto budget=CaptureBufferBudget(m_RenderWidth,m_RenderHeight,GetEffectiveFramesInFlight(),
            std::uint64_t(m_TransparencyConfig.captureBudgetMiB)*1024u*1024u,temporal,workload.ProducerMotionBytesPerSlot());
        if(temporal && !passes->HasTemporalSurfaceTargets({m_RenderWidth,m_RenderHeight},GetEffectiveFramesInFlight()))
        {
            if(!WaitForDevice() || !passes->ConfigureTemporalSurfaceTargetsAtIdle({m_RenderWidth,m_RenderHeight},GetEffectiveFramesInFlight()))
                throw std::runtime_error("Cannot allocate current temporal surface targets before measurement");
        }
        else if(!temporal)retireTemporalTargets();
        if(temporal && !EnsureTemporalSurfaceOutputDescriptors(error))throw std::runtime_error(error);
        if(!m_TransparencyCapture.ConfigureMeasurementAtIdle(*this,m_RenderWidth,m_RenderHeight,budget,error))return false;
        return ConfigureBoundedTransparencyResources(passes, workload, error);
    }
    catch(const std::exception& failure){error=failure.what();return false;}
}

void VansVKDevice::BindTransparencyWorkspace()
{
    const auto slot = GetFrameResourceSlot();
    const auto global = m_Scene->GetGlobalDescriptorSet();
    const auto* metadata = m_TransparencyCapture.GetBuffer(slot, VansTransparencyCaptureBuffer::Metadata);
    const auto* measurement = m_TransparencyCapture.GetMeasurementBuffer();
    const auto* parameters = metadata ? metadata : measurement;
    if (!parameters)
        throw std::runtime_error("Transparency workspace has no frame parameters");
    const auto* measurementStorage = measurement ? measurement : parameters;

    auto* descriptors = VansVKDescriptorManager::GetInstance();
    const bool newSet = m_TransparencyBoundGlobalSets[slot] != global;
    const bool captureChanged = newSet || m_TransparencyBoundMetadata[slot] != parameters->GetNativeBuffer();
    const bool measurementChanged = newSet || m_TransparencyBoundMeasurement[slot] != measurementStorage->GetNativeBuffer();
    const auto write = [&](std::uint32_t binding, const VansVKBuffer& buffer, VkDeviceSize range)
    {
        descriptors->WriteBufferDescriptor(global, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{buffer.GetNativeBuffer(), 0u, range}});
    };
    if (captureChanged)
    {
        const auto* keys = m_TransparencyCapture.GetBuffer(slot, VansTransparencyCaptureBuffer::Keys);
        const auto* records = m_TransparencyCapture.GetBuffer(slot, VansTransparencyCaptureBuffer::Records);
        keys = keys ? keys : parameters;
        records = records ? records : parameters;
        write(GLOBAL_BINDING_TRANSPARENCY_PARAMETERS, *parameters, sizeof(VansTransparencyCaptureParamsGPU));
        write(GLOBAL_BINDING_TRANSPARENCY_KEYS, *keys, keys->GetBufferSize());
        write(GLOBAL_BINDING_TRANSPARENCY_RECORDS, *records, records->GetBufferSize());
        write(GLOBAL_BINDING_TRANSPARENCY_METADATA, *parameters, parameters->GetBufferSize());
        if (metadata && m_TransparencyCapture.GetLayout()->rainParametersOffsetWords)
        {
            descriptors->WriteBufferDescriptor(global, GLOBAL_BINDING_RAIN_TRANSPORT_PARAMETERS,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{metadata->GetNativeBuffer(),
                    m_TransparencyCapture.GetLayout()->rainParametersOffsetWords * 4u,
                    VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS * 4u}});
        }
    }
    if (measurementChanged)
        write(GLOBAL_BINDING_TRANSPARENCY_MEASUREMENT, *measurementStorage, measurementStorage->GetBufferSize());
    if (captureChanged || measurementChanged)
        descriptors->CommitDescriptorUpdates();

    m_TransparencyBoundGlobalSets[slot] = global;
    m_TransparencyBoundMetadata[slot] = parameters->GetNativeBuffer();
    m_TransparencyBoundMeasurement[slot] = measurementStorage->GetNativeBuffer();
}

void VansVKDevice::BindTransparencyResolveInputs(VansRenderPassManager* passes, const VansTransparencyCaptureWorkload& workload)
{
    std::string error;
    m_TransparencyOpaqueInput = VK_NULL_HANDLE;
    m_TransparencyHairInput = VK_NULL_HANDLE;
    const auto slot = GetFrameResourceSlot();
    if (workload.RequiresRadianceQueries())
    {
        const auto targets = passes->GetSceneColorSnapshotTargetCount();
        if (!targets) throw std::runtime_error("Radiance-query capture requires its owned opaque background input");
        m_TransparencyOpaqueInput = passes->GetRawSurfaceRadianceSnapshot(std::min(slot,targets-1u)).GetImage();
    }
    auto* descriptors = VansVKDescriptorManager::GetInstance();

    if (!EnsureTransparencyResolveDescriptors(error)) throw std::runtime_error(error);
    const auto view = passes->GetColor().GetImageView();
    const bool hair = m_CurrentRenderSceneSnapshot.features.hasHair;
    if (hair && slot >= passes->GetHairFrameTargetCount())
        throw std::runtime_error("Hair capture requires the current frame's lighting statistics");
    auto& hairLighting = hair ? passes->GetHairColor(slot) : passes->GetColor();
    const auto hairView = hairLighting.GetImageView();
    if (hair) m_TransparencyHairInput = hairLighting.GetImage();
    if (m_TransparencyResolveViews[slot] != view || m_TransparencyHairResolveViews[slot] != hairView)
    {
        descriptors->WriteImageDescriptor(m_TransparencyResolveSets[slot], 0u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->WriteImageDescriptor(m_TransparencyResolveSets[slot], 1u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{hairLighting.GetSampler(), hairView, hair ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();
        m_TransparencyResolveViews[slot] = view;
        m_TransparencyHairResolveViews[slot] = hairView;
    }
}

bool VansVKDevice::ConfigureBoundedTransparencyResources(VansRenderPassManager* passes,
    const VansTransparencyCaptureWorkload& workload, std::string& error)
{
    const auto slots = GetEffectiveFramesInFlight();
    const auto range = GetDeviceProperties().limits.maxStorageBufferRange;
    const auto budget = CaptureBufferBudget(workload.Width(), workload.Height(), slots,
        std::uint64_t(m_TransparencyConfig.captureBudgetMiB) * 1024u * 1024u,
        TemporalOutputsNeeded(m_TransparencyConfig, workload, m_UpscalerManager.GetEffectiveConfig().backend),
        workload.ProducerMotionBytesPerSlot());
    const auto measurementBytes = m_TransparencyCapture.GetMeasurementLayout()->totalBytes;
    if (measurementBytes >= budget)
    {
        error = "Transparency measurement exhausts the shared GPU budget";
        return false;
    }
    const auto workspaceBudget = budget - measurementBytes;
    auto request = m_TransparencyCapture.GetRequest();
    const auto& required = workload.QueryCapacity();
    // A temporarily offscreen glass producer can reuse the existing query pool on return.
    if (!request || request->width != workload.Width() || request->height != workload.Height() ||
        request->frameSlotCount != slots || m_TransparencyCapture.GetLayout()->workspaceBytes > workspaceBudget ||
        (!request->residentQueries && workload.RequiresRadianceQueries()) ||
        request->queries.viewMediaPrefixes != required.viewMediaPrefixes ||
        request->queries.rainKernelSources != required.rainKernelSources)
    {
        request = VansChooseBoundedTransparencyWorkspace(workload, slots, range, workspaceBudget, error);
        if (!request) return false;
        if (!WaitForDevice())
        {
            error = "Cannot retire GPU transparency workspace readers";
            return false;
        }
        if (!m_TransparencyCapture.ConfigureAtIdle(*this, *request, error)) return false;
        m_TransparencyBoundMetadata.fill(VK_NULL_HANDLE);
        VANS_LOG("[Transparency] GPU workspace ready: pages=" << request->activeTileCapacity <<
            " protected=" << request->protectedRecordCapacity <<
            " workspaceBytes=" << m_TransparencyCapture.GetLayout()->workspaceBytes);
    }

    std::vector<VansTransparencyCaptureWindow> rainWindows;
    const auto& layout = *m_TransparencyCapture.GetLayout();
    constexpr auto tile = VANS_TRANSPARENCY_TILE_SIZE;
    if (required.rainKernelSources)
    {
        const auto pages = static_cast<std::uint32_t>(std::min<std::uint64_t>(layout.tileCount,
            layout.rainScratchWordCount / (3u * tile * tile)));
        auto windows = VansBuildTransparencyCaptureWindows(workload.Width(), workload.Height(), pages,
            0u, 1u, VansTransparencyMaximumCaptureWindows, error);
        if (!windows) return false;
        rainWindows = std::move(*windows);
    }
    m_TransparencyCaptureRegion.reset();
    if (workload.HasRasterCoverage())
    {
        const auto coverage = workload.Coverage();
        const auto x = coverage.x / tile * tile;
        const auto y = coverage.y / tile * tile;
        const auto right = std::min(workload.Width(), (coverage.x + coverage.width + tile - 1u) / tile * tile);
        const auto bottom = std::min(workload.Height(), (coverage.y + coverage.height + tile - 1u) / tile * tile);
        m_TransparencyCaptureRegion = VansTransparencyCaptureWindow{x, y, right - x, bottom - y};
    }
    BindTransparencyWorkspace();
    BindTransparencyResolveInputs(passes, workload);
    if (workload.RequiresRadianceQueries())
        m_TransparencyOpaqueInput = passes->GetRawSurfaceRadianceSnapshot(GetFrameResourceSlot()).GetImage();
    m_TransparencyCaptureWorkload = workload;
    m_TransparencyRainBackgroundWindows = std::move(rainWindows);
    m_TransparencyFrameActive = true;
    return true;
}

void VansVKDevice::PrepareCloudPrefixQueryInputs(VansRenderPassManager* passes,VansVKCommandBuffer& command)
{
    if (m_TransparencyCloudInputsReady) return;
    const auto slot=GetFrameResourceSlot();
    auto* clouds = m_Scene->GetVolumetricCloudSystem();
    auto* nearMedia = m_Scene->GetNearMediaSystem();
    if (!clouds || !nearMedia) throw std::runtime_error("Cloud surface query inputs are unavailable");
    const auto resources = clouds->GetSamplingResources(slot);
    if (!resources.parameters.buffer || !resources.mainNoise.imageView || !resources.detailNoise.imageView)
        throw std::runtime_error("Cloud surface query sampling resources are unavailable");
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    const auto set = m_TransparencyResolveSets.at(slot);
    descriptors->WriteBufferDescriptor(set,SCENE_MEDIA_BINDING_CLOUD_PARAMETERS,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,{resources.parameters});
    descriptors->WriteImageDescriptor(set,SCENE_MEDIA_BINDING_CLOUD_MAIN_NOISE,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{resources.mainNoise});
    descriptors->WriteImageDescriptor(set,SCENE_MEDIA_BINDING_CLOUD_DETAIL_NOISE,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{resources.detailNoise});
    auto& depth = passes->GetDepth(GetCurrentGBufferTargetSlot());
    descriptors->WriteImageDescriptor(set,SCENE_MEDIA_BINDING_DEPTH,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{depth.GetSampler(),depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
    // 必须在同帧 NearMedia 录制完成后选择当前 ping-pong 注入纹理。
    descriptors->WriteImageDescriptor(set,SCENE_MEDIA_BINDING_MEDIA_INJECTION,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {nearMedia->GetCurrentInjectionDescriptor()});
    descriptors->WriteImageDescriptor(set,SCENE_MEDIA_BINDING_CLEAR_AERIAL,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {m_Scene->GetAtmosphereSystem()->GetClearAerialScatteringDescriptor()});
    if (m_TransparencyCaptureWorkload.RequiresHairMediaLighting())
    {
        auto& depths=passes->GetHairLayerDepthBuffer(slot);
        descriptors->WriteBufferDescriptor(set,SCENE_MEDIA_BINDING_HAIR_DEPTHS,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{depths.GetNativeBuffer(),0u,depths.GetBufferSize()}});
    }
    descriptors->CommitDescriptorUpdates();
    if (!m_TransparencyCapture.RecordBeginMediaQueries(slot,command))
        throw std::runtime_error("Cannot initialize frame media query status");
    m_TransparencyCloudInputsReady=true;
}

void VansVKDevice::RecordTransparencyRainSource(VansRenderPassManager* passes,VansVKCommandBuffer& command)
{
    if(!m_TransparencyFrameActive || !m_TransparencyCaptureWorkload.QueryCapacity().rainKernelSources) return;
    if(m_TransparencyRainRecorded) throw std::runtime_error("Rain source was recorded twice in the same frame");
    // Rain 背景核也是该 Set 的消费者；所有 Cloud/Hair 绑定必须在首次使用之前冻结。
    // 不能在 Hair 或最终 Resolve 时更新已经写入同一命令缓冲的普通 descriptor Set。
    if(m_TransparencyCaptureWorkload.QueryCapacity().viewMediaPrefixes)
        PrepareCloudPrefixQueryInputs(passes,command);
    auto* rain=m_Scene->GetRainRenderSystem();
    if(!rain) throw std::runtime_error("Missing Rain source owner");
    const auto slot=GetFrameResourceSlot();
    const auto header=m_TransparencyCapture.GetRainHeader(m_TransparencyCaptureWorkload.PrimitiveCount(),
        GetDeviceProperties().limits.subTexelPrecisionBits);
    if(!header || !m_TransparencyCapture.RecordRainParameters(slot,*header,
        m_CurrentRenderSceneSnapshot.postProcess.depthOfField,command))
        throw std::runtime_error("Cannot publish Rain source and the current DOF parameter snapshot");
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    auto& color=passes->GetColor();
    auto& position=passes->GetGbuffer2(GetCurrentGBufferTargetSlot());
    descriptors->WriteImageDescriptor(m_TransparencyResolveSets[slot],SCENE_MEDIA_BINDING_GBUFFER_POSITION,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{position.GetSampler(),position.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->CommitDescriptorUpdates();
    const auto dispatch=[&](const char* name,const VansTransparencyResolveParamsGPU* region,std::uint32_t linearPixels=0u)
    {
        auto* shader=VansShaderManager::Get().FindComputeShader(name);
        if(!shader) throw std::runtime_error(std::string("Missing Rain source shader: ")+name);
        if(linearPixels)
        {
            const auto groups=(linearPixels+255u)/256u;
            const auto x=std::min(groups,GetDeviceProperties().limits.maxComputeWorkGroupCount[0]);
            command.EnsureComputeShader(*shader,{m_Scene->GetGlobalDescriptorSetLayout()});
            command.DispatchCompute(*shader,x,(groups+x-1u)/x,1u,{m_Scene->GetGlobalDescriptorSet()},
                region,region?sizeof(*region):0u);
        }
        else
        {
            command.EnsureComputeShader(*shader,{m_Scene->GetGlobalDescriptorSetLayout(),m_TransparencyResolveLayout});
            command.DispatchCompute(*shader,(region->width+7u)/8u,(region->height+7u)/8u,1u,
                {m_Scene->GetGlobalDescriptorSet(),m_TransparencyResolveSets[slot]},region,sizeof(*region));
        }
        CaptureBarrier(command);
    };
    const auto draw=[&](std::uint32_t mode,const VkRect2D& region)
    {
        passes->BeginRenderPass(passes->m_TransparencyCapturePass,command,m_globalRenderStateData,
            static_cast<int>(GetCurrentGBufferTargetSlot()));
        command.SetScissor(0u,{region});
        if(!rain->RecordSource(command,m_globalRenderStateData,header->firstToken,mode,region))
        { passes->EndRenderPass(command,m_globalRenderStateData);throw std::runtime_error("Cannot record Rain source geometry"); }
        passes->EndRenderPass(command,m_globalRenderStateData);
        CaptureBarrier(command);
    };
    dispatch("TransparencyRainSourceInit",nullptr,m_RenderWidth*m_RenderHeight);
    draw(VANS_TRANSPARENCY_RAIN_SOURCE_CACHE,{{0,0},{m_RenderWidth,m_RenderHeight}});
    VkImageMemoryBarrier ready{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ready.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    ready.oldLayout=color.GetImageLayout();ready.newLayout=VK_IMAGE_LAYOUT_GENERAL;
    ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    ready.image=color.GetImage();ready.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{},{},{ready});
    color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
    const VansTransparencyResolveParamsGPU full{0u,0u,m_RenderWidth,m_RenderHeight,0u,0u,0u,0u};
    dispatch("TransparencyRainBackground",&full);
    for (const auto& window : m_TransparencyRainBackgroundWindows)
    {
        const VansTransparencyResolveParamsGPU region{window.x,window.y,window.width,window.height,1u,0u,0u,0u};
        dispatch("TransparencyRainBackgroundClear",&region,window.width*window.height);
        draw(VANS_TRANSPARENCY_RAIN_SOURCE_BACKGROUND,
            {{static_cast<std::int32_t>(window.x),static_cast<std::int32_t>(window.y)},{window.width,window.height}});
        dispatch("TransparencyRainBackground",&region);
    }
    ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    ready.oldLayout=VK_IMAGE_LAYOUT_GENERAL;ready.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,{},{},{ready});
    color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m_TransparencyRainRecorded=true;
    m_TransparencyFrameRecorded=true;
}

void VansVKDevice::RecordTransparencyRainPrefix(VansRenderPassManager* passes,VansVKCommandBuffer& command,
    const VansTransparencyCaptureWindow& region)
{
    const auto slot=GetFrameResourceSlot();
    auto* clear=VansShaderManager::Get().FindComputeShader("TransparencyRainInverseClear");
    auto* prefix=VansShaderManager::Get().FindComputeShader("TransparencyRainPrefix");
    if(!clear || !prefix) throw std::runtime_error("Rain prefix query programs are unavailable");
    const auto groups=static_cast<std::uint32_t>((std::uint64_t(m_RenderWidth)*m_RenderHeight+255u)/256u);
    const auto x=std::min(groups,GetDeviceProperties().limits.maxComputeWorkGroupCount[0]);
    command.EnsureComputeShader(*clear,{m_Scene->GetGlobalDescriptorSetLayout()});
    command.DispatchCompute(*clear,x,(groups+x-1u)/x,1u,{m_Scene->GetGlobalDescriptorSet()});
    CaptureBarrier(command);
    const VansTransparencyResolveParamsGPU parameters{region.x,region.y,region.width,region.height,0u,0u,0u,0u};
    command.EnsureComputeShader(*prefix,{m_Scene->GetGlobalDescriptorSetLayout(),m_TransparencyResolveLayout});
    command.DispatchCompute(*prefix,(region.width+7u)/8u,(region.height+7u)/8u,1u,
        {m_Scene->GetGlobalDescriptorSet(),m_TransparencyResolveSets[slot]},&parameters,sizeof(parameters));
    CaptureBarrier(command);
    // The source cache is only an accelerator. If full, native Splash
    // rasterization scatters every original contribution through the exact
    // inverse kernel support of this retained world window/peel.
    passes->BeginRenderPass(passes->m_TransparencyCapturePass,command,m_globalRenderStateData,
        static_cast<int>(GetCurrentGBufferTargetSlot()));
    command.SetScissor(0u,{{{0,0},{m_RenderWidth,m_RenderHeight}}});
    auto* rain=m_Scene->GetRainRenderSystem();
    if(!rain || !rain->RecordSource(command,m_globalRenderStateData,m_TransparencyCaptureWorkload.PrimitiveCount(),
        VANS_TRANSPARENCY_RAIN_SOURCE_PREFIX,{{0,0},{m_RenderWidth,m_RenderHeight}}))
    { passes->EndRenderPass(command,m_globalRenderStateData);throw std::runtime_error("Rain prefix rerasterization failed"); }
    passes->EndRenderPass(command,m_globalRenderStateData);
    CaptureBarrier(command);
}

void VansVKDevice::RecordTransparencyMeasurement(VansRenderPassManager* passes, VansVKCommandBuffer& command,
    VansTransparencyFrozenFrame& frozen)
{
    const auto slot = frozen.frameSlot;
    std::string error;
    if (!m_TransparencyCapture.RecordMeasurementBegin(
        slot, frozen.frameNumber, m_TransparencyCaptureWorkload.PrimitiveCount(), command))
        throw std::runtime_error("Cannot begin current transparency measurement");
    const auto measurementFrame = m_TransparencyCapture.GetMeasurementParameters();
    if (!measurementFrame || measurementFrame->width != m_RenderWidth || measurementFrame->height != m_RenderHeight)
        throw std::runtime_error("Transparency measurement lost its frozen extent");
    // Count 不求值背景颜色，但生产 Shader 仍静态引用同一采样 descriptor。
    // 为新建帧槽的全部 mip 记录真实首次布局转换；实际查询的背景内容仍由原复制流程生产。
    if (const auto targets = passes->GetSceneColorSnapshotTargetCount())
    {
        auto& background = passes->GetRawSurfaceRadianceSnapshot(std::min(slot, targets - 1u));
        if (background.GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED)
        {
            VkImageMemoryBarrier readable{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            readable.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            readable.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            readable.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            readable.srcQueueFamilyIndex = readable.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            readable.image = background.GetImage();
            readable.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, background.GetImageCreateInfo().mipLevels, 0u, 1u};
            command.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {}, {}, {readable});
        }
    }
    const auto region = m_TransparencyCaptureWorkload.Coverage();
    passes->BeginRenderPass(passes->m_TransparencyCapturePass, command, m_globalRenderStateData,
        static_cast<int>(GetCurrentGBufferTargetSlot()));
    if (!m_Scene->BuildTransparencyCaptureSubmission(m_globalRenderStateData, m_TransparencyCaptureWorkload, frozen.submission, error))
    {
        passes->EndRenderPass(command, m_globalRenderStateData);
        throw std::runtime_error(error);
    }
    const VkRect2D scissor{{static_cast<std::int32_t>(region.x), static_cast<std::int32_t>(region.y)},
        {region.width, region.height}};
    command.SetScissor(0u, {scissor});
    if (!m_Scene->RecordTransparencyCaptureSubmission(command, m_globalRenderStateData, frozen.submission, region, false, error))
    {
        passes->EndRenderPass(command, m_globalRenderStateData);
        throw std::runtime_error(error);
    }
    passes->EndRenderPass(command, m_globalRenderStateData);
    CaptureBarrier(command);
    m_TransparencyParticleUpload = frozen.submission.particleBuffer;
}

void VansVKDevice::MeasureTransparencyFrame(VansRenderPassManager* passes, VansVKCommandBuffer& command)
{
    if (!m_TransparencyFrameActive || !m_TransparencyCaptureWorkload.HasRasterCoverage() ||
        m_TransparencyFrozenFrame) return;
    VANS_PROFILE_SCOPE("Transparency::MeasureFrame", Vans::ProfileCategory::RenderPrepare);
    auto frozen = std::make_shared<VansTransparencyFrozenFrame>();
    frozen->frameNumber = GetFrameRecordingSerial();
    frozen->frameSlot = GetFrameResourceSlot();
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Transparency Fragment Measurement");
    if (m_TransparencyCaptureWorkload.RequiresRadianceQueries())
        PrepareRawSurfaceRadianceSnapshot(passes, command);
    RecordTransparencyMeasurement(passes, command, *frozen);
    m_TransparencyFrozenFrame = std::move(frozen);
}

void VansVKDevice::RecordTransparencyRawCapture(VansRenderPassManager* passes,VansVKCommandBuffer& command) try
{
    MeasureTransparencyFrame(passes,command);
    if (!m_TransparencyCaptureRegion ||
        (!m_TransparencyCaptureWorkload.RequiresRadianceQueries() && !m_TransparencyCaptureWorkload.RequiresHairMediaLighting())) return;
    const auto frame=m_TransparencyCapture.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
    if (!frame) throw std::runtime_error("Raw transparency capture parameters are unavailable");
    if(m_TransparencyRawCaptureRecorded) throw std::runtime_error("Raw surface capture recorded twice");
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Transparency Raw Capture");
    const auto slot=GetFrameResourceSlot();
    if(frame->mediaPrefixOffsetWords!=0u && !m_TransparencyCapture.RecordBeginMediaQueries(slot,command))
        throw std::runtime_error("Cannot initialize raw surface query status");
    auto draw=MakeCaptureDraw(*m_Scene,passes,passes->m_TransparencyCapturePass,command,m_globalRenderStateData,
        m_TransparencyFrozenFrame,GetCurrentGBufferTargetSlot(),m_TransparencyCaptureWorkload.RequiresRadianceQueries());
    RecordCaptureWindow(*this, *m_Scene, m_TransparencyCapture, slot, command, *m_TransparencyCaptureRegion, draw,true,
        m_TransparencyFrozenFrame->submission.HasRawProfileClasses());
    m_TransparencyRawCaptureRecorded=true;
    m_TransparencyFrameRecorded=true;
}
catch(const std::exception& failure)
{
    VANS_LOG_ERROR("[Transparency] RecordTransparencyRawCapture: " << failure.what());
    throw;
}

void VansVKDevice::RecordTransparencyScene(VansRenderPassManager* passes, VansVKCommandBuffer& command) try
{
    if (!m_TransparencyFrameActive) return;
    MeasureTransparencyFrame(passes,command);
    if (m_TransparencyCaptureWorkload.QueryCapacity().rainKernelSources && !m_TransparencyRainRecorded)
        throw std::runtime_error("Rain source must be captured before DOF and world-layer resolution");
    if (!m_TransparencyCaptureRegion)
    {
        const auto slot=GetFrameResourceSlot();
        if(!m_TransparencyCapture.RecordClear(slot,command) ||
            !m_TransparencyCapture.RecordParameters(slot,VANS_TRANSPARENCY_MODE_CAPTURE,0u,command))
            throw std::runtime_error("Cannot initialize empty measured transparency frame");
        RecordTemporalSurfaceOutputs(passes,command,{0u,0u,m_RenderWidth,m_RenderHeight,0u,0u,0u,0u},true);
        CompleteTemporalSurfaceOutputs(passes,command);
        m_TransparencyFrameRecorded=true;return;
    }
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Unified Transparency");
    const auto slot = GetFrameResourceSlot();
    m_TransparencyFrameRecorded = true;
    const auto frame = *m_TransparencyCapture.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
    VansComputeShader* cloudPrefix = nullptr;
    if (frame.mediaPrefixOffsetWords != 0u)
    {
        cloudPrefix=VansShaderManager::Get().FindComputeShader("CloudSurfacePrefix");
        if (!cloudPrefix) throw std::runtime_error("Cloud surface prefix shader is unavailable");
        PrepareCloudPrefixQueryInputs(passes,command);
    }
    auto& color = passes->GetColor();
    VkImageMemoryBarrier ready{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    ready.oldLayout = color.GetImageLayout(); ready.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ready.srcQueueFamilyIndex = ready.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ready.image = color.GetImage(); ready.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {}, {}, {ready});
    if (m_TransparencyHairInput != VK_NULL_HANDLE)
    {
        VkMemoryBarrier hairReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        hairReady.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        hairReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{hairReady});
    }
    auto* resolve = VansShaderManager::Get().FindComputeShader("TransparencySurfaceResolve");
    if (!resolve) throw std::runtime_error("Missing transparency surface resolve program");
    RecordTemporalSurfaceOutputs(passes,command,{0u,0u,m_RenderWidth,m_RenderHeight,0u,0u,0u,0u},true);
    const bool radianceQueries = m_TransparencyCaptureWorkload.RequiresRadianceQueries();
    // 保留同一份记录，供背景查询与介质前缀读取。
    const auto querySource = radianceQueries
        ? VANS_TRANSPARENCY_QUERY_RESIDENT_RECORDS : VANS_TRANSPARENCY_QUERY_STORED_SUFFIX;
    const auto recordResolve=[&](const VansTransparencyResolveParamsGPU& parameters)
    {
        command.EnsureComputeShader(*resolve,{m_Scene->GetGlobalDescriptorSetLayout(),m_TransparencyResolveLayout});
        command.DispatchCompute(*resolve,(parameters.width+7u)/8u,(parameters.height+7u)/8u,1u,
            {m_Scene->GetGlobalDescriptorSet(),m_TransparencyResolveSets[slot]},&parameters,sizeof(parameters));
        CaptureBarrier(command);
    };
    const auto compose=[&](const VansTransparencyResolveParamsGPU& parameters)
    {
        VkImageMemoryBarrier attachment=ready;
        attachment.srcAccessMask=VK_ACCESS_SHADER_READ_BIT;
        attachment.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        attachment.oldLayout=VK_IMAGE_LAYOUT_GENERAL;attachment.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,{}, {},{attachment});
        color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        passes->BeginRenderPass(passes->m_VansTransparentPass,command,m_globalRenderStateData,static_cast<int>(GetCurrentGBufferTargetSlot()));
        m_globalRenderStateData.vertexInputBindingDescriptions=nullptr;
        m_globalRenderStateData.vertexInputAttributeDescriptions=nullptr;
        for(const auto mode : {VANS_TRANSPARENCY_COMPOSITE_LINEAR,VANS_TRANSPARENCY_COMPOSITE_NATIVE_ALPHA})
        {
            auto* shader=VansShaderManager::Get().FindGraphicsShader(mode==VANS_TRANSPARENCY_COMPOSITE_NATIVE_ALPHA ? "TransparencyCompositeAlpha" : "TransparencyComposite");
            if(!shader) { passes->EndRenderPass(command,m_globalRenderStateData);throw std::runtime_error("Missing shared transparency attachment program"); }
            auto* pipeline=command.EnsureGraphicsShader(*shader,m_globalRenderStateData,{m_Scene->GetGlobalDescriptorSetLayout()});
            if(!pipeline) { passes->EndRenderPass(command,m_globalRenderStateData);throw std::runtime_error("Shared transparency attachment pipeline unavailable"); }
            command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,*shader,0u,{m_Scene->GetGlobalDescriptorSet()},{});
            command.BindGraphicsPipeline(*pipeline);
            auto output=parameters;output.compositionMode=mode;
            command.UpdatePushConstants(*pipeline,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0u,sizeof(output),&output);
            command.SetScissor(0u,{{{static_cast<std::int32_t>(parameters.x),static_cast<std::int32_t>(parameters.y)},
                {parameters.width,parameters.height}}});
            command.Draw(3u,1u,0u,0u);
        }
        if (radianceQueries)
        {
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Transparency Glass Overflow");
            m_Scene->DrawTransParentNodes();
        }
        passes->EndRenderPass(command,m_globalRenderStateData);
        attachment.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        attachment.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        attachment.oldLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;attachment.newLayout=VK_IMAGE_LAYOUT_GENERAL;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{}, {},{attachment});
        color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
    };
    const auto stateOffset=static_cast<std::uint32_t>(m_TransparencyCapture.GetLayout()->resolveStateOffsetWords);
    const auto& region = *m_TransparencyCaptureRegion;
    if (m_TransparencyRawCaptureRecorded)
    {
        // 保留 GPU 发布的紧凑布局，仅恢复发丝前缀临时切换的阶段。
        if (!m_TransparencyCapture.RestorePackedCaptureMode(slot, command))
            throw std::runtime_error("Cannot restore frozen raw capture parameters");
        CaptureBarrier(command);
    }
    else
    {
        auto draw = MakeCaptureDraw(*m_Scene, passes, passes->m_TransparencyCapturePass,
            command, m_globalRenderStateData, m_TransparencyFrozenFrame, GetCurrentGBufferTargetSlot(), radianceQueries);
        RecordCaptureWindow(*this, *m_Scene, m_TransparencyCapture, slot, command, region, draw);
    }
    const auto firstPhase = radianceQueries ? VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX : VANS_TRANSPARENCY_RESOLVE_SURFACES;
    VansTransparencyResolveParamsGPU output{region.x, region.y, region.width, region.height, firstPhase, querySource, stateOffset, 0u};
    if (cloudPrefix)
    {
        command.EnsureComputeShader(*cloudPrefix, {m_Scene->GetGlobalDescriptorSetLayout(), m_TransparencyResolveLayout});
        command.DispatchCompute(*cloudPrefix, (region.width + 7u) / 8u, (region.height + 7u) / 8u, 1u,
            {m_Scene->GetGlobalDescriptorSet(), m_TransparencyResolveSets[slot]}, &output, sizeof(output));
        CaptureBarrier(command);
    }
    if (m_TransparencyCaptureWorkload.QueryCapacity().rainKernelSources)
        RecordTransparencyRainPrefix(passes, command, region);
    recordResolve(output);
    if (radianceQueries)
    {
        output.phase = VANS_TRANSPARENCY_RESOLVE_QUERY_SUFFIX;
        recordResolve(output);
    }
    compose(output);
    RecordTemporalSurfaceOutputs(passes, command, output, false);
    CompleteTemporalSurfaceOutputs(passes,command);
    ready.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    ready.oldLayout = VK_IMAGE_LAYOUT_GENERAL; ready.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {}, {}, {ready});
    color.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

catch (const std::exception& failure)
{
    VANS_LOG_ERROR("[Transparency] RecordTransparencyScene: " << failure.what());
    throw;
}

void VansVKDevice::AppendTransparencyFrameResources(VansFrameSubmitNode& node)
{
    if (m_SceneMediaBackgroundRecorded)
    {
        constexpr const char* names[]{"RawOpaqueSceneColor","Depth","SceneColor","WaterGBufferNormal",
            "WaterGBufferPositionDepth","AtmosphereAerialClearScattering"};
        for (std::size_t i=0;i<m_SceneMediaBackgroundResources.size();++i)
        {
            const bool output = i == 2u;
            const auto layout = i == 1u ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
                i == 5u ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VansSubmitResourceAccess resource;
            resource.name = names[i];
            // RawOpaque 在同一 graphics node 中先生产，再供背景/折射读取；声明整个 node 的并集。
            resource.stages = i == 0u ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                (output ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : 0u);
            resource.access = i == 0u ? VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT :
                output ? VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
            resource.layout = layout;
            resource.image = true;
            resource.write = output || i == 0u;
            // Water GBuffer 和清空 Aerial 与既有 producer 一样跨帧共享；主帧附件沿用帧槽生命周期。
            resource.persistent = i >= 3u;
            resource.physical = VansPhysicalResourceIdentity::ForImage(m_SceneMediaBackgroundResources[i]);
            node.resources.push_back(std::move(resource));
        }
    }
    if (!m_TransparencyFrameRecorded) return;
    if (const auto* measurement = m_TransparencyCapture.GetMeasurementBuffer(); measurement && m_TransparencyCaptureRegion)
    {
        VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
        stages |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        access |= VK_ACCESS_TRANSFER_WRITE_BIT;
        node.resources.push_back({"TransparencyMeasurement", stages, access,
            VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
            VansPhysicalResourceIdentity::ForBuffer(measurement->GetNativeBuffer())});
    }
    if (m_TransparencyCaptureWorkload.QueryCapacity().viewMediaPrefixes)
    {
        AppendNearMediaReads(node,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
        if (m_TransparencyCaptureWorkload.RequiresHairMediaLighting())
        {
            auto* passes=VansRenderPassManager::GetInstance();
            node.resources.push_back({"HairLayerDepths",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_UNDEFINED,
                false,true,false,false,VansPhysicalResourceIdentity::ForBuffer(passes->GetHairLayerDepthBuffer(GetFrameResourceSlot()).GetNativeBuffer())});
        }
        const auto resources = m_Scene->GetVolumetricCloudSystem()->GetSamplingResources(GetFrameResourceSlot());
        for (std::size_t i=0;i<resources.noiseImages.size();++i)
            node.resources.push_back({i == 0u ? "CloudMainNoise" : "CloudDetailNoise",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,true,false,true,false,
                VansPhysicalResourceIdentity::ForImage(resources.noiseImages[i])});
        node.resources.push_back({"CloudSurfaceParameters",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,false,false,false,false,VansPhysicalResourceIdentity::ForBuffer(resources.parameters.buffer)});
    }
    constexpr const char* names[]{"TransparencyMetadata", "TransparencyKeys", "TransparencyRecords"};
    for (std::size_t role = 0; role < m_TransparencyCapture.BufferCount; ++role)
    {
        const auto* buffer = m_TransparencyCapture.GetBuffer(GetFrameResourceSlot(), static_cast<VansTransparencyCaptureBuffer>(role));
        node.resources.push_back({names[role],
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                (role==0u ? VK_ACCESS_TRANSFER_READ_BIT : 0u), VK_IMAGE_LAYOUT_UNDEFINED,
            false, true, true, false, VansPhysicalResourceIdentity::ForBuffer(buffer->GetNativeBuffer())});
    }
    if (m_TransparencyParticleUpload != VK_NULL_HANDLE)
        node.resources.push_back({"TransparencyParticleUpload", VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            false, false, false, false, VansPhysicalResourceIdentity::ForBuffer(m_TransparencyParticleUpload)});
    if (m_TransparencyOpaqueInput != VK_NULL_HANDLE)
        node.resources.push_back({"OpaqueSceneColor",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true,true,true,false,VansPhysicalResourceIdentity::ForImage(m_TransparencyOpaqueInput)});
    AppendTransparencyTemporalResources(node, true);
    if (m_TransparencyHairInput != VK_NULL_HANDLE)
        // 同一 node 包含 Hair Lighting attachment 生产和 Resolve 采样，不能只声明最后一次读取。
        node.resources.push_back({"HairLighting",VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true,true,false,false,VansPhysicalResourceIdentity::ForImage(m_TransparencyHairInput)});
}

void VansVKDevice::AppendTransparencyTemporalResources(VansFrameSubmitNode& node, bool write)
{
    if (!UsesTemporalSurfaceOutputs()) return;
    auto* passes = VansRenderPassManager::GetInstance();
    const auto slot = GetFrameResourceSlot();
    const std::array<VansVKImage*,4> images{&passes->GetTemporalSurfaceDepth(slot), &passes->GetTemporalSurfaceMotion(slot),
        &passes->GetTemporalSurfaceCoverage(slot), &passes->GetTemporalSurfaceReactive(slot)};
    constexpr const char* names[]{"TemporalSurfaceDepth", "TemporalSurfaceMotion", "TemporalSurfaceCoverage", "TemporalSurfaceReactive"};
    for (std::size_t i = 0; i < images.size(); ++i)
        node.resources.push_back({names[i], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | (write ? VK_ACCESS_SHADER_WRITE_BIT : 0u), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true, write, false, false, VansPhysicalResourceIdentity::ForImage(images[i]->GetImage())});
}

void VansVKDevice::DestroyTransparencyResources()
{
    DestroyTransparencyResolveDescriptors();
    ReleaseTransparencyCaptureResources();
    m_SceneMediaBackgroundResources.fill(VK_NULL_HANDLE);
    m_SceneMediaBackgroundRecorded = false;
}

void VansVKDevice::ReleaseTransparencyCaptureResources()
{
    m_TransparencyFrozenFrame.reset();
    m_TemporalSurfaceOutputsRecorded=false;
    if(auto* passes=VansRenderPassManager::GetInstance()) passes->DestroyTemporalSurfaceTargetsAtIdle();
    m_TransparencyRawCaptureRecorded=false;
    m_TransparencyCapture.ShutdownAtIdle();
    m_TransparencyBoundGlobalSets.fill(VK_NULL_HANDLE);
    m_TransparencyBoundMetadata.fill(VK_NULL_HANDLE);
    m_TransparencyBoundMeasurement.fill(VK_NULL_HANDLE);
    m_TransparencyResolveViews.fill(VK_NULL_HANDLE);
    m_TransparencyParticleUpload = VK_NULL_HANDLE;
    m_TransparencyOpaqueInput = VK_NULL_HANDLE;
    m_TransparencyHairInput = VK_NULL_HANDLE;
    m_TransparencyCloudInputsReady = false;
    m_TransparencyCaptureRegion.reset();
    m_TransparencyRainBackgroundWindows.clear();
    m_TransparencyCaptureWorkload = {};
    m_TransparencyFrameActive = m_TransparencyFrameRecorded = m_TransparencyRainRecorded = false;
}



}
