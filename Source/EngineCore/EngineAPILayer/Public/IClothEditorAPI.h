#pragma once
#include "EditorMathDTOs.h"
#include "../../AssetCore/Serialization/VansSerializedValue.h"
#include "../../PhysicsCore/Cloth/VansClothSettings.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
struct ClothAuthoringMesh
{
    struct Sphere { Vec3 center;float radius=0; };
    std::string fingerprint;
    std::vector<Vec3> positions;
    std::vector<Vec3> worldPositions;
    std::vector<std::uint32_t> triangles,capsuleSpherePairs;
    std::vector<Sphere> collisionSpheres;
    std::string diagnostic;
};
struct ClothEditorStatus
{
    bool configured = false, preview = false, simulating = false;
    std::uint32_t steps = 0, substeps = 0, contacts = 0, presentationCorrections = 0;
    std::uint32_t microsteps=0,materialSweeps=0,contactIterations=0,retries=0;
    std::uint64_t candidatePairs=0,continuousTests=0,scratchBytes=0;
    float maximumStrain=0,minimumGap=0;
    double unconsumedSeconds=0;
    double droppedSeconds = 0;
    float maximumPresentationCorrection = 0;
    // 最近完成固定 tick 的最大边长比；未就绪时没有样本，不以默认值伪装测量。
    std::optional<float> maximumStretchRatio;
    std::string diagnostic;
};
class IClothEditorAPI
{
public:
    virtual ~IClothEditorAPI() = default;
    virtual bool GetClothAuthoringMesh(const std::string& entityGuid, ClothAuthoringMesh& mesh, std::string& error) const = 0;
    virtual bool SetClothPreview(const std::string& entityGuid, bool playing, bool reset, std::string& error) = 0;
    virtual bool ValidateClothData(const std::string& entityGuid,const VansSerializedValue& data,std::string& error) const = 0;
    virtual bool BakeClothSimulationMesh(const std::string& entityGuid,const VansSerializedValue& draft,
        const VansEngine::VansClothSimulationBakeSettings& settings,VansSerializedValue& baked,std::string& error) const = 0;
    virtual ClothEditorStatus GetClothStatus(const std::string& entityGuid) const = 0;
};
}
