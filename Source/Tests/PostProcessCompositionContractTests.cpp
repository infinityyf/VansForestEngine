#include "../EngineCore/PostProcessCore/VansPostProcessCompositor.h"
#include "../EngineCore/SceneCore/VansScenePostProcessComponentConfig.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/CameraCore/VansCameraCore.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>

namespace
{
bool Expect(bool condition, const char* message)
{
    if (!condition) std::cerr << "[PostProcessComposition] " << message << '\n';
    return condition;
}
bool Near(float a, float b) { return std::abs(a - b) < 1e-4f; }
}

bool RunPostProcessCompositionContractTests()
{
    using namespace VansGraphics;
    std::string error;
    Vans::VansCameraRuntime cameras;
    Vans::VansCameraViewSnapshot baseView;
    baseView.lookSources = {{1, 1}};
    const auto mainView = Vans::VansCameraRuntime::MainView();
    Vans::VansCameraContributionRequest shot;
    shot.view = mainView;
    shot.owner = {Vans::VansMakeStableId<Vans::VansCameraContributionDomainIdTag>("PostProcess.Contract"), {1, 1}};
    shot.channels = Vans::VansCameraChannel_LookSource;
    shot.blendMode = Vans::VansCameraBlendMode::Weighted;
    shot.weight = 0.25f;
    shot.value.lookSources = {{2, 1}};
    if (!cameras.SetBaseView(mainView, baseView, error)) return Expect(false, error.c_str());
    const auto shotHandle = cameras.AddContribution(shot, error);
    auto camera = cameras.ResolveView(mainView).snapshot;
    if (!Expect(bool(shotHandle) && camera.lookSources.size() == 2 &&
        Near(camera.lookSources[0].weight, 0.75f) && Near(camera.lookSources[1].weight, 0.25f),
        "Look sources did not follow the camera owner's blend")) return false;
    shot.value.lookSources.clear();
    shot.weight = 1;
    if (!cameras.UpdateContribution(shotHandle, shot, error)) return Expect(false, error.c_str());
    if (!Expect(cameras.ResolveView(mainView).snapshot.lookSources.empty(),
        "A camera without a look inherited an unrelated camera profile")) return false;
    cameras.ReleaseContribution(shotHandle);
    if (!Expect(cameras.ResolveView(mainView).snapshot.lookSources.size() == 1,
        "Releasing a shot did not restore the base camera source")) return false;

    using Stage = VansPostProcessLayerStage;
    const glm::mat4 worldToView(1);
    VansPostProcessCompositor compositor;
    VansPostProcessProfile authoring, result;
    authoring.m_ExposureCompensation = 1.0f;
    authoring.m_Saturation = 0.8f;
    VansPostProcessPatch first, second;
    first.values.m_ExposureCompensation = 3.0f;
    second.values.m_ExposureCompensation = 5.0f;
    if (!Expect(VansCompilePostProcessFieldMask({"exposure.exposureCompensation"}, first.fields, error),
        "Known field mask rejected")) return false;
    second.fields = first.fields;
    std::vector<std::size_t> rejected = first.fields;
    if (!Expect(!VansCompilePostProcessFieldMask({"exposure.missing"}, rejected, error) && rejected == first.fields,
        "Unknown field did not fail atomically") ||
        !Expect(!VansCompilePostProcessFieldMask({"exposure.exposureCompensation", "exposure.exposureCompensation"}, rejected, error),
        "Duplicate field accepted")) return false;

    std::vector<VansPostProcessLayer> layers{{&first, 0.5f, Stage::Spatial, 0, "room"}};
    if (!Expect(compositor.Resolve(authoring, layers, worldToView, result, error) &&
        Near(result.m_ExposureCompensation, 2.0f) && Near(result.m_Saturation, 0.8f),
        "Spatial patch did not preserve unselected authoring fields")) return false;
    layers = {{&second, 0.5f, Stage::Camera, 0, "camera-b"}, {&first, 0.5f, Stage::Camera, 0, "camera-a"}};
    if (!Expect(compositor.Resolve(authoring, layers, worldToView, result, error) && Near(result.m_ExposureCompensation, 4.0f),
        "Camera crossfade was applied sequentially instead of by source weight")) return false;
    layers = {{&first, 0.25f, Stage::Camera, 0, "camera-a"}};
    if (!Expect(compositor.Resolve(authoring, layers, worldToView, result, error) && Near(result.m_ExposureCompensation, 1.5f),
        "Uncovered camera weight lost the underlying look")) return false;
    layers = {{&second, 1, Stage::Spatial, 2, "b"}, {&first, 1, Stage::Spatial, 1, "a"}};
    if (!Expect(compositor.Resolve(authoring, layers, worldToView, result, error) && Near(result.m_ExposureCompensation, 5),
        "Spatial priority was not deterministic")) return false;

    std::uint64_t a = 0, b = 0;
    if (!Expect(compositor.Begin("a", 0, a, error) && compositor.Begin("b", 0, b, error) &&
        compositor.Update("b", b, second, 1, error) && compositor.Update("a", a, first, 1, error),
        "Transient contribution setup failed")) return false;
    layers.clear();
    if (!Expect(compositor.Resolve(authoring, layers, worldToView, result, error) && Near(result.m_ExposureCompensation, 3) &&
        Near(authoring.m_ExposureCompensation, 1), "Transient writes mutated authoring or lost evaluator write order")) return false;
    authoring.m_ExposureCompensation = 2;
    if (!Expect(compositor.Release("a", a, error) && compositor.Release("b", b, error), "Release failed")) return false;
    layers.clear();
    if (!Expect(compositor.Resolve(authoring, layers, worldToView, result, error) && Near(result.m_ExposureCompensation, 2),
        "Release restored a stale authoring copy")) return false;
    compositor.Clear();
    std::uint64_t fresh = 0;
    if (!Expect(compositor.Begin("a", 0, fresh, error) && fresh != a &&
        !compositor.Update("a", a, first, 1, error), "Clear allowed a stale token to alias a new owner")) return false;
    compositor.Clear();

    VansPostProcessPatch lowerBound;
    lowerBound.values.m_MinExposureStops = 10;
    lowerBound.values.m_MaxExposureStops = 12;
    if (!VansCompilePostProcessFieldMask({"exposure.minOffsetStops"}, lowerBound.fields, error)) return false;
    authoring.m_MaxExposureStops = 4;
    layers = {{&lowerBound, 1, Stage::Spatial, 0, "invalid-mixed-bounds"}};
    if (!Expect(!compositor.Resolve(authoring, layers, worldToView, result, error),
        "Individually valid patches produced unchecked inverted bounds")) return false;
    authoring.m_MaxExposureStops = 16;

    VansPostProcessPatch focus;
    focus.focusTargetWorld = glm::vec3(3, 0, 10);
    if (!Expect(VansCompilePostProcessFieldMask({"dof.focusDistance"}, focus.fields, error), "Focus mask failed")) return false;
    layers = {{&focus, 1, Stage::Camera, 0, "camera"}};
    if (!Expect(compositor.Resolve(authoring, layers, glm::lookAt(glm::vec3(0,0,4),glm::vec3(0,0,10),glm::vec3(0,1,0)), result, error) && Near(result.m_FocusDistance, 6),
        "Tracking focus ignored the final camera pose")) return false;
    VansPostProcessVolumeGeometry volume;
    volume.halfExtents = glm::vec3(1);
    volume.blendDistance = 2;
    auto model = glm::scale(glm::translate(glm::mat4(1), {10, 0, 0}), {2, 1, 1});
    if (!Expect(Near(VansPostProcessVolumeWeight(volume, model, {12, 0, 0}), 1) &&
        Near(VansPostProcessVolumeWeight(volume, model, {13, 0, 0}), 0.5f) &&
        Near(VansPostProcessVolumeWeight(volume, model, {14, 0, 0}), 0),
        "Volume falloff did not use world metres after object scaling")) return false;
    volume.shape=VansPostProcessVolumeShape::Sphere;
    if(!Expect(Near(VansPostProcessVolumeWeight(volume,model,{10,2,0}),1) &&
        Near(VansPostProcessVolumeWeight(volume,model,{10,3,0}),0.5f),
        "Sphere did not retain a spherical world radius under nonuniform scale")) return false;

    using V = Vans::VansSerializedValue;
    Vans::VansScenePostProcessVolumeConfig config;
    auto data = Vans::VansDefaultPostProcessVolumeData();
    if (!Expect(Vans::VansReadPostProcessVolumeData(data, config, error) && !config.profile && config.overrideFields.empty(),
        "Default volume was not neutral")) return false;
    data.objectFields.push_back({"projectName", V::String("forbidden")});
    if (!Expect(!Vans::VansReadPostProcessVolumeData(data, config, error), "Unknown volume data accepted")) return false;
    data = V::Object({{"profile", V::Object({{"path", V::String("look.pprofile")}})}});
    if (!Expect(!Vans::VansReadPostProcessVolumeData(data, config, error), "Path reference bypassed asset GUID ownership")) return false;
    data = V::Object({{"focusTarget", V::Object({{"entityGuid", V::String("00000000-0000-0000-0000-000000000001")}})}});
    return Expect(!Vans::VansReadPostProcessVolumeData(data, config, error), "Tracking focus without an override field accepted");
}
