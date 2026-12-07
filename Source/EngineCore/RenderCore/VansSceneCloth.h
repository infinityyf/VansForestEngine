#pragma once

#include "../PhysicsCore/Cloth/VansClothWorld.h"
#include "../AnimationCore/VansClothBindingResolver.h"
#include "../SceneRuntime/VansRuntimeHandle.h"
#include "Animation/VansClothRenderBinding.h"
#include "../SceneCore/VansSceneClothConfig.h"

namespace VansGraphics
{
class VansRenderNode;

struct VansClothComponentUpdate
{
    std::string entityGuid,componentGuid;
    std::optional<Vans::VansSceneClothConfig> config;
    bool enabled=true;
};

struct VansClothStatus
{
    bool configured = false;
    bool preview = false;
    VansEngine::VansClothDiagnostics simulation;
    std::optional<float> maximumStretchRatio;
    std::string diagnostic;
};

struct VansClothSurfaceSnapshot
{
    std::string geometryFingerprint,diagnostic;
    std::vector<glm::vec3> restLocalPositions,worldPositions;
    std::vector<std::uint32_t> triangleIndices,capsuleSpherePairs;
    std::vector<glm::vec4> collisionSpheres;
    std::vector<float> sourceVertices,sourceTexCoords;
    std::uint32_t sourceStrideBytes=0;
    glm::mat4 rootWorld{1};
};

// Scene composition only. Authoring values belong to the typed component;
// these are resolved identities, immutable topology and owned render resources.
struct VansSceneClothRuntime
{
    struct Proxy
    {
        Vans::VansEntityHandle entity;
        std::uint32_t transform = UINT32_MAX;
        std::uint32_t generation = 0;
    };
    Vans::VansComponentHandle component;
    VansEngine::VansClothInstanceHandle instance;
    VansRenderNode* renderNode = nullptr;
    std::shared_ptr<const VansEngine::VansClothPreparedMesh> mesh;
    std::unique_ptr<VansClothRenderBinding> renderBinding;
    std::shared_ptr<const VansRenderClothGeometry> publishedGeometry;
    Vans::VansComponentHandle animationSource;
    std::uint64_t skeletonSignature = 0;
    glm::dmat4 attachmentReference{1};
    std::vector<VansClothPinSkinData> pinSkin;
    std::vector<Proxy> proxies;
    std::vector<std::uint32_t> capsulePairs;
    VansEngine::VansClothFrameInput input;
    std::vector<glm::vec3> restPresentation;
    glm::mat4 restRoot{1};
    std::vector<glm::vec3> restPins;
    bool restDependenciesAvailable=false;
    enum class PresentationMode { Uninitialized, Rest, Simulated, Frozen };
    PresentationMode presentationMode=PresentationMode::Uninitialized;
    bool reset = true;
    VansRenderFrameId historyResetFrame;
    VansClothStatus status;
};
}
