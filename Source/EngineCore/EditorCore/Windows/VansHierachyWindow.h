#pragma once

#include "VansBaseWindowComponent.h"
#include <cstdint>
#include <memory>

namespace VansGraphics
{
class VansHierachuWindow final : public VansBaseWindowComponent
{
public:
    VansHierachuWindow();
    ~VansHierachuWindow() override;
    void Update(Vans::EditorAPI::IEngineEditorAPI&) override;
    void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
private:
    struct View;
    std::unique_ptr<View> m_View;
    std::unique_ptr<View> m_SuspendedSceneView;
    std::uint64_t m_SelectionRevision = 0;
};
}
