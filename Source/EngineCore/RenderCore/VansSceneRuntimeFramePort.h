#pragma once

#include "../RuntimeCore/VansRuntimeFrameScheduler.h"

class VansScriptContext;
namespace VansGraphics { class VansScene; }

namespace Vans
{

// 调度器只对就绪场景调用阶段，脚本上下文由宿主在场景绑定时设置。
class VansSceneRuntimeFramePort final : public IVansRuntimeFramePort
{
public:
    VansSceneRuntimeFramePort(VansGraphics::VansScene* scene, VansScriptContext* scriptContext);

    void BeginAudioMixFrame() override;
    void SyncPhysicsTransforms(const VansRuntimeFrameContext& context) override;
    void UpdateNonCameraScripts(const VansRuntimeFrameContext& context) override;
    void AdvanceCameraRuntime(const VansRuntimeFrameContext& context) override;
    void UpdateActionsEarly(const VansRuntimeFrameContext& context) override;
    void PrepareNavigation(const VansRuntimeFrameContext& context) override;
    void UpdateNavigation(const VansRuntimeFrameContext& context) override;
    void UpdateAI(const VansRuntimeFrameContext& context) override;
    void PrepareCharacterLocomotion(const VansRuntimeFrameContext& context) override;
    void FlushCharacterControllerTransforms(const VansRuntimeFrameContext& context) override;
    void UpdateTimelinesPostScript(const VansRuntimeFrameContext& context) override;
    void RunActionLateContinuation(const VansRuntimeFrameContext& context) override;
    void BeginCameraControlFrame(const VansRuntimeFrameContext& context) override;
    void UpdateCameraScripts(const VansRuntimeFrameContext& context) override;
    void CaptureCameraControlBase(const VansRuntimeFrameContext& context) override;
    void UpdateTimelinesCamera(const VansRuntimeFrameContext& context) override;
    void AdvanceCrowd(const VansRuntimeFrameContext& context) override;
    void ResolveCameraControlFrame(const VansRuntimeFrameContext& context) override;

private:
    VansGraphics::VansScene* m_Scene;
    VansScriptContext* m_ScriptContext;
};
}
