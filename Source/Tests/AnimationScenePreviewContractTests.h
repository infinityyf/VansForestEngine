#pragma once

#include <string>

namespace VansGraphics { class VansVKDevice; }
void TestAnimationScenePreviewGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);
void TestAnimationDependencyPlanGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);
