#pragma once
#include "EditorScenePreviewFixture.h"

namespace VansTests
{
struct ClothEditorFrameSource final : VansGraphics::IVansRenderFrameSource
{
    VansGraphics::VansScene* scene=nullptr;
    double gameplayDelta=0,renderDelta=0;
    bool rejectPreparedFrame=false;
    std::optional<VansGraphics::VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(
        const VansGraphics::VansRenderFramePreparationContext& context) override
    {
        auto input=context;
        input.timing.deltaSeconds=gameplayDelta;input.timing.renderDeltaSeconds=renderDelta;
        using Output=std::optional<VansGraphics::VansRenderFrameSourceOutput>;
        // 直接接收返回值；避免转发实参再次保留整份快照临时。
        auto output=std::unique_ptr<Output>(new Output(scene->PrepareMainThreadRenderFrame(input)));
        if(rejectPreparedFrame){rejectPreparedFrame=false;return std::nullopt;}
        return std::move(*output);
    }
};
}
