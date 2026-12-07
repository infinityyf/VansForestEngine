#pragma once

#include <functional>

namespace VansGraphics { class VansVKDevice; enum class VansPresentationMode; }
bool TestMeshGeometryGpuContract(bool deviceOnly,
    const std::function<void(VansGraphics::VansVKDevice&)>& additionalChecks = {}, unsigned viewportSize = 64);
bool TestMeshGeometryGpuContract(bool deviceOnly,
    const std::function<void(VansGraphics::VansVKDevice&)>& additionalChecks, unsigned viewportSize,
    VansGraphics::VansPresentationMode presentationMode);
void TestTextureReaderRetirementGpu(VansGraphics::VansVKDevice& device);
void TestWaterMeshResidencyGpu(VansGraphics::VansVKDevice& device, int meshDim);
