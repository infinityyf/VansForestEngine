#pragma once

#include "../PhysicsCore/Hair/VansHairSimulation.h"
#include "../AssetCore/Serialization/VansSerializedValue.h"

namespace Vans
{
struct VansSceneHairPhysicsConfig
{
    VansHairSimulationSettings simulation;
    std::vector<VansHairGuide> guides;
    std::vector<VansHairAttachmentRegion> attachments;
    std::uint32_t guideCount = 24;
    std::uint32_t pointsPerGuide = 8;
    bool rootAtMinimumV = true;
    bool collideWithPhysics = true;
    bool enabled = true;
};

// Shared current-schema reader and default factory used by Scene and Inspector.
VansSerializedValue VansDefaultHairPhysicsData();
VansSerializedValue VansWriteHairGuides(const std::vector<VansHairGuide>& guides);
VansSerializedValue VansWriteHairAttachments(const std::vector<VansHairAttachmentRegion>& regions);
bool VansReadHairPhysicsData(const VansSerializedValue& data, VansSceneHairPhysicsConfig& config, std::string& error);
}
