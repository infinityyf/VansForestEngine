#pragma once

#include <string>

namespace VansGraphics { class VansVKDevice; }
void TestLocalAnimatorSceneGpu(VansGraphics::VansVKDevice&, const std::string&, const std::string&, int captureFrames = 195);
void TestAnimationScenePreviewGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);
void TestAnimationDependencyPlanGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);

void TestSplineIKSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestGameFiberSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestLightGoesOnSliceGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestLightGoesOnLocomotionGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
void TestLightGoesOnLightingGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot);
