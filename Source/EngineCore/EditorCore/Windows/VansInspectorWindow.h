#pragma once

#include "VansBaseWindowComponent.h"

#include <memory>

namespace Vans::EditorAPI
{
class IAudioEditorAPI;
}

namespace VansGraphics
{
class VansEditorSceneDocumentSession;
class VansInspectorWindow final : public VansBaseWindowComponent
{
public:
    VansInspectorWindow(Vans::EditorAPI::IAudioEditorAPI& audioAPI, VansEditorSceneDocumentSession& sceneDocuments);
    ~VansInspectorWindow() override;
    bool HasPendingEntityDraft() const;
    void RequestParticleGraph();

private:
    void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;

    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
}
