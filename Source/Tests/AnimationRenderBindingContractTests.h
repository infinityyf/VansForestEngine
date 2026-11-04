#pragma once
#include <string>

bool RunAnimationRenderBindingContractTests();

namespace VansGraphics { class VansVKDevice; }
void TestAnimationRenderBindingGpu(VansGraphics::VansVKDevice& device);
void TestAnimationClothBindingGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot);
