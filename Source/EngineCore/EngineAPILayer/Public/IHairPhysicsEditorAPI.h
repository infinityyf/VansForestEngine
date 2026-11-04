#pragma once
#include "../../AssetCore/Serialization/VansSerializedValue.h"
#include <cstdint>
#include <string>

namespace Vans::EditorAPI
{
struct HairPhysicsEditorStatus
{
    bool configured = false, preview = false, simulating = false;
    std::uint32_t guides = 0, segments = 0, colliders = 0, unsupportedColliders = 0, steps = 0, contacts = 0;
    std::uint32_t attachedVertices = 0, attachedPoints = 0;
    std::uint32_t maximumAttachmentRegions = 0;
    bool colliderBudgetExceeded = false;
    float droppedSeconds = 0.0f, maximumStretchRatio = 1.0f;
    std::string diagnostic;
};
class IHairPhysicsEditorAPI
{
public:
    virtual ~IHairPhysicsEditorAPI() = default;
    virtual bool GenerateHairPhysicsGuides(const std::string& entityGuid, const VansSerializedValue& data,
        VansSerializedValue& guides, std::string& error) = 0;
    virtual bool GenerateHairPhysicsAttachment(const std::string& entityGuid, const VansSerializedValue& data,
        VansSerializedValue& region, std::string& error) = 0;
    virtual bool SetHairPhysicsPreview(const std::string& entityGuid, bool playing, bool reset, std::string& error) = 0;
    virtual HairPhysicsEditorStatus GetHairPhysicsStatus(const std::string& entityGuid) const = 0;
};
}
