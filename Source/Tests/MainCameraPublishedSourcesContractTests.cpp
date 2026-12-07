#define VK_NO_PROTOTYPES
#include "../EngineCore/RenderCore/VulkanCore/VansMainCameraVisibilityState.h"
#include "../EngineCore/RenderCore/VansRenderFrame.h"
#include "../EngineCore/RenderCore/VansDrawSubmission.h"
#include "../EngineCore/RenderCore/VansRenderSceneSnapshot.h"
#include "../EngineCore/RenderCore/VansRenderWorld.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>

namespace
{
using namespace VansGraphics;

VansRenderBounds BoundsAt(float x)
{
    return MakeRenderBoundsFromLocalAABB(glm::vec3(-.1f),glm::vec3(.1f),
        glm::translate(glm::mat4(1.f),glm::vec3(x,0,0)));
}

bool RunPublishedSources()
{
    // 大型帧值放在堆上；CPU 合同不申请 Vulkan 资源。
    auto state=std::make_unique<VansMainCameraVisibilityState>();
    auto scene=std::make_unique<VansRenderSceneFrameSnapshot>();
    auto world=std::make_unique<VansRenderWorld>();
    scene->sceneReady=true;scene->sceneEpoch=11;
    VansRenderViewSnapshot view;
    view.view=glm::mat4(1.f);view.projection=glm::mat4(1.f);
    view.position=glm::vec3(0);view.forward=glm::vec3(0,0,-1);
    view.viewportWidth=1280;view.viewportHeight=720;
    view.fieldOfViewRadians=glm::radians(60.f);view.nearClip=.1f;view.farClip=1000.f;
    VansRenderMutationBatch create;
    for(unsigned i=0;i<132;++i)
    {
        VansRenderProxyStaticData data{0u,true};
        data.spatial={BoundsAt(i%3==0?0.f:3.f),VansRenderSpatialCamera,VansRenderSpatialCamera};
        data.spatialDebugName="Published retained source";
        create.AddCreate({i,1},data);
    }
    if(!world->Apply(create))return false;
    const auto opaque=VansMainCameraCullClass::Opaque;
    const auto fill=[&](bool detailAt65) {
        scene->mainCameraCull.Clear();
        for(unsigned i=0;i<130;++i)
            if(i==65 && detailAt65)
            {
                if(!scene->mainCameraCull.AppendDetailed({i,1},opaque,{"Dynamic replacement",BoundsAt(0)}))return false;
            }
            else if(!scene->mainCameraCull.AppendRetained({i,1},opaque))return false;
        return scene->mainCameraCull.AppendRetained({0,1},opaque) &&
            scene->mainCameraCull.AppendRetained({0,1},opaque) &&
            scene->mainCameraCull.AppendDetailed({503,1},opaque,{"Detailed inside",BoundsAt(0)}) &&
            scene->mainCameraCull.AppendDetailed({504,1},opaque,{"Detailed outside",BoundsAt(3)});
    };
    unsigned serial=1;
    const auto prepare=[&] {
        VANS_SET_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
        state->PrepareFrame(view,*scene,*world,serial%2,serial);++serial;
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    };
    VansDrawSubmissionList gpuInput;gpuInput.packets.resize(1);
    const auto visible=[&](VansRenderProxyHandle proxy,bool expected) {
        gpuInput.packets[0].mainCameraProxy=proxy;
        const auto decision=state->PrepareGpuDrawDecisions(gpuInput)[0];
        state->ResolveGpuDrawPreparation(false);
        return state->ShouldDraw(proxy)==expected && decision==glm::uvec2(UINT32_MAX,expected?1u:0u);
    };
    if(!fill(false) || scene->mainCameraCull.Inputs().PageCount()<3)return false;
    prepare();
    // 44 个静态命中、同 proxy 的另两项、一个动态命中；未知句柄仍保守可见。
    if(state->GetActiveCandidateCount()!=47 || !visible({0,1},true) || !visible({65,1},false) ||
        !visible({503,1},true) || !visible({504,1},false) || !visible({900,1},true))return false;
    auto frozen=std::make_unique<VansRenderSceneFrameSnapshot>(*scene);
    prepare();
    if(state->GetActiveCandidateCount()!=47 || !visible({65,1},false))return false;

    // 相同输入长度跨页改分类，不允许旧 retained 与 dynamic roster 同时残留。
    if(!fill(true))return false;
    prepare();
    if(state->GetActiveCandidateCount()!=48 || !visible({65,1},true) ||
        frozen->mainCameraCull.Inputs()[65].detailIndex!=VansRenderMainCameraCullInput::Retained)return false;
    scene->mainCameraCull=frozen->mainCameraCull;
    prepare();
    if(state->GetActiveCandidateCount()!=47 || !visible({65,1},false))return false;
    if(!scene->mainCameraCull.AppendRetained({131,1},opaque) ||
        !scene->mainCameraCull.AppendDetailed({505,1},opaque,{"Added detailed",BoundsAt(0)}))return false;
    prepare();
    if(state->GetActiveCandidateCount()!=48 || !visible({131,1},false) || !visible({505,1},true))return false;

    // 收缩、同长度替换和 scene epoch 更换都必须清除旧位置映射。
    scene->mainCameraCull.Clear();
    if(!scene->mainCameraCull.AppendRetained({65,1},opaque) ||
        !scene->mainCameraCull.AppendDetailed({600,1},opaque,{"After shrink",BoundsAt(0)}))return false;
    prepare();
    if(state->GetActiveCandidateCount()!=1 || !visible({65,1},false) || !visible({503,1},true))return false;
    scene->mainCameraCull.Clear();
    if(!scene->mainCameraCull.AppendDetailed({65,1},opaque,{"Same count detailed",BoundsAt(0)}) ||
        !scene->mainCameraCull.AppendRetained({1,1},opaque))return false;
    prepare();
    if(state->GetActiveCandidateCount()!=1 || !visible({65,1},true) || !visible({1,1},false))return false;
    ++scene->sceneEpoch;prepare();
    if(state->GetActiveCandidateCount()!=1 || !visible({1,1},false))return false;

    // 重复 proxy 不被合并；原始 source 顺序仍决定同 proxy 最后一次判定。
    scene->mainCameraCull.Clear();
    if(!scene->mainCameraCull.AppendDetailed({0,1},opaque,{"First near",BoundsAt(0)}) ||
        !scene->mainCameraCull.AppendRetained({0,1},opaque) ||
        !scene->mainCameraCull.AppendDetailed({0,1},opaque,{"Last far",BoundsAt(3)}))return false;
    prepare();
    if(state->GetActiveCandidateCount()!=2 || !visible({0,1},false))return false;
    scene->mainCameraCull.Clear();
    if(!scene->mainCameraCull.AppendDetailed({0,1},opaque,{"First far",BoundsAt(3)}) ||
        !scene->mainCameraCull.AppendRetained({0,1},opaque) ||
        !scene->mainCameraCull.AppendDetailed({0,1},opaque,{"Last near",BoundsAt(0)}))return false;
    prepare();
    if(state->GetActiveCandidateCount()!=1 || !visible({0,1},true))return false;

    // 退役的 generation 不应遮蔽同槽号的新 proxy。
    scene->mainCameraCull.Clear();
    if(!scene->mainCameraCull.AppendRetained({1,1},opaque))return false;
    prepare();
    if(!visible({1,1},false) || !visible({1,2},true))return false;
    state->Reset();
    if(!visible({1,1},true))return false;
    prepare();
    if(!visible({1,1},false))return false;
    scene->mainCameraCull.Clear();prepare();
    return state->GetActiveCandidateCount()==0 && visible({1,1},true);
}
}

bool RunMainCameraPublishedSourcesContractTests()
{
    const bool passed=RunPublishedSources();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    if(passed)std::cout<<"MAIN_CAMERA_PUBLISHED_SOURCES_PASS pages=3 retained_detailed=pass resize=pass "
        "duplicates=pass source_order=pass epoch=pass reset=pass generation=pass\n";
    return passed;
}
