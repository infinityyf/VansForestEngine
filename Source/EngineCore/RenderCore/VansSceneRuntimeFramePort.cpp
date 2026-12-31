#include "VansSceneRuntimeFramePort.h"

#include "VansScene.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../Util/VansProfiler.h"

namespace Vans
{
VansSceneRuntimeFramePort::VansSceneRuntimeFramePort(VansGraphics::VansScene* scene, VansScriptContext* scriptContext)
    : m_Scene(scene), m_ScriptContext(scriptContext)
{
}

void VansSceneRuntimeFramePort::BeginAudioMixFrame()
{
    m_Scene->GetAudioManager()->BeginMixFrame();
}

void VansSceneRuntimeFramePort::SyncPhysicsTransforms(const VansRuntimeFrameContext&)
{
    VANS_PROFILE_SCOPE("Physics::SyncRigidBodies", ProfileCategory::Physics);
    m_Scene->UpdatePhysicsTransforms();
}

void VansSceneRuntimeFramePort::UpdateNonCameraScripts(const VansRuntimeFrameContext&)
{
    m_Scene->BeginDrawFrame();
    VANS_PROFILE_SCOPE("Script::Update", ProfileCategory::Script);
    if (m_ScriptContext)
        m_ScriptContext->VansScriptUpdateNonCameraScripts();
}

void VansSceneRuntimeFramePort::AdvanceCameraRuntime(const VansRuntimeFrameContext& context)
{
    m_Scene->AdvanceCameraRuntime(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::UpdateActionsEarly(const VansRuntimeFrameContext& context)
{
    VANS_PROFILE_SCOPE("GameplayAction::TickEarly", ProfileCategory::Script);
    m_Scene->UpdateActionsEarly(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::PrepareNavigation(const VansRuntimeFrameContext&)
{
    m_Scene->PrepareNavigation();
}

void VansSceneRuntimeFramePort::UpdateNavigation(const VansRuntimeFrameContext& context)
{
    m_Scene->UpdateNavigation(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::UpdateAI(const VansRuntimeFrameContext& context)
{
    VANS_PROFILE_SCOPE("AI::Update", ProfileCategory::Script);
    m_Scene->UpdateAI(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::PrepareCharacterLocomotion(const VansRuntimeFrameContext& context)
{
    m_Scene->PrepareCharacterLocomotion(static_cast<float>(context.m_DeltaSeconds));
}

void VansSceneRuntimeFramePort::FlushCharacterControllerTransforms(const VansRuntimeFrameContext&)
{
    VANS_PROFILE_SCOPE("Physics::FlushCharacterController", ProfileCategory::Physics);
    m_Scene->UpdateCharControllerTransforms();
}

void VansSceneRuntimeFramePort::UpdateTimelinesPostScript(const VansRuntimeFrameContext& context)
{
    VANS_PROFILE_SCOPE("Timeline::PostScript", ProfileCategory::Script);
    m_Scene->UpdateTimelinesPostScript(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::RunActionLateContinuation(const VansRuntimeFrameContext&)
{
    m_Scene->RunActionLateContinuation();
}

void VansSceneRuntimeFramePort::BeginCameraControlFrame(const VansRuntimeFrameContext&)
{
    m_Scene->BeginCameraControlFrame();
}

void VansSceneRuntimeFramePort::UpdateCameraScripts(const VansRuntimeFrameContext&)
{
    VANS_PROFILE_SCOPE("Script::UpdateCameraScripts", ProfileCategory::Script);
    if (m_ScriptContext)
        m_ScriptContext->VansScriptUpdateCameraScripts();
}

void VansSceneRuntimeFramePort::CaptureCameraControlBase(const VansRuntimeFrameContext&)
{
    m_Scene->CaptureCameraControlBase();
}

void VansSceneRuntimeFramePort::UpdateTimelinesCamera(const VansRuntimeFrameContext& context)
{
    VANS_PROFILE_SCOPE("Timeline::Camera", ProfileCategory::Script);
    m_Scene->UpdateTimelinesCamera(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::AdvanceCrowd(const VansRuntimeFrameContext& context)
{
    m_Scene->AdvanceCrowd(context.m_DeltaSeconds);
}

void VansSceneRuntimeFramePort::ResolveCameraControlFrame(const VansRuntimeFrameContext&)
{
    m_Scene->ResolveCameraControlFrame();
}
}
