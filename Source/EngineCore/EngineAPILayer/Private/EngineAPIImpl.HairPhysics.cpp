#include "EngineAPIImpl.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/VansSceneHairPhysics.h"
#include "../../RenderCore/VansRenderSystem.h"
#include "../../RenderCore/VansGraphicsDevice.h"

namespace Vans::EditorAPI
{
namespace
{
class HairGeometryReadBarrier final : public VansGraphics::IVansRenderThreadTransaction
{
public:
    bool Execute(VansGraphics::VansGraphicsDevice& device) override { return device.WaitForIdle(); }
};
}
bool EngineAPIImpl::GenerateHairPhysicsGuides(const std::string& entityGuid, const VansSerializedValue& data,
    VansSerializedValue& guides, std::string& error)
{
    VansSceneHairPhysicsConfig config;
    if (!VansReadHairPhysicsData(data, config, error)) return false;
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    if (!scene || !m_RenderSystem || !m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<HairGeometryReadBarrier>()))
    { error = "Hair guide generation requires an idle, loaded editor scene"; return false; }
    std::vector<VansHairGuide> generated;
    if (!scene->GenerateHairPhysicsGuides(entityGuid, config, generated, error)) return false;
    guides = VansWriteHairGuides(generated);
    return true;
}
bool EngineAPIImpl::GenerateHairPhysicsAttachment(const std::string& entityGuid, const VansSerializedValue& data,
    VansSerializedValue& region, std::string& error)
{
    VansSceneHairPhysicsConfig config;
    if (!VansReadHairPhysicsData(data, config, error)) return false;
    if (config.attachments.size() >= VansHairMaximumAttachmentRegions)
    { error = "Hair attachments have reached the current region budget"; return false; }
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    if (!scene || !m_RenderSystem || !m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<HairGeometryReadBarrier>()))
    { error = "Hair attachment authoring requires an idle, loaded editor scene"; return false; }
    return scene->GenerateHairPhysicsAttachment(entityGuid, config, region, error);
}

bool EngineAPIImpl::SetHairPhysicsPreview(const std::string& entityGuid, bool playing, bool reset, std::string& error)
{
    error.clear();
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    if (!scene || !scene->SetHairPhysicsPreview(entityGuid, playing, reset))
    { error = "Hair preview requires a configured HairPhysics component in Edit mode"; return false; }
    return true;
}
HairPhysicsEditorStatus EngineAPIImpl::GetHairPhysicsStatus(const std::string& entityGuid) const
{
    HairPhysicsEditorStatus result;
    result.maximumAttachmentRegions = static_cast<std::uint32_t>(VansHairMaximumAttachmentRegions);
    const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
    if (!scene) return result;
    const auto status = scene->GetHairPhysicsStatus(entityGuid);
    result.configured = status.configured; result.preview = status.preview; result.simulating = status.simulating;
    result.guides = status.guides; result.segments = status.segments; result.colliders = status.colliders;
    result.attachedVertices = status.attachedVertices; result.attachedPoints = status.attachedPoints;
    result.unsupportedColliders = status.unsupportedColliders; result.colliderBudgetExceeded = status.colliderBudgetExceeded;
    result.steps = status.simulation.steps; result.contacts = status.simulation.contacts;
    result.droppedSeconds = status.simulation.droppedSeconds; result.maximumStretchRatio = status.simulation.maximumStretchRatio;
    result.diagnostic = status.diagnostic;
    return result;
}
}
