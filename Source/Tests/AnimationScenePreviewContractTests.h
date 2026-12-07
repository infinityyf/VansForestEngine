#pragma once

#include <string>

namespace VansGraphics { class VansVKDevice; }
void TestAnimationScenePreviewGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);
void TestAnimationDependencyPlanGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);

void TestSplineIKSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestGameFiberSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestLightGoesOnSliceGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestLightGoesOnLightingGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
