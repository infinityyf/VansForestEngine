#pragma once

#include <functional>

namespace VansGraphics { class VansVKDevice; }
bool TestMeshGeometryGpuContract(bool deviceOnly,
    const std::function<void(VansGraphics::VansVKDevice&)>& additionalChecks = {}, unsigned viewportSize = 64);
void TestWaterMeshResidencyGpu(VansGraphics::VansVKDevice& device, int meshDim);
