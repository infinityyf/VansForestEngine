#pragma once
namespace VansGraphics { class VansVKDevice; }
void VerifyCascadeShadowReceiverGpu(VansGraphics::VansVKDevice& device);
void VerifyPunctualShadowReceiverGpu(VansGraphics::VansVKDevice& device);
void VerifyRectShadowPCSSGpu(VansGraphics::VansVKDevice& device);
void VerifyMaterialCoverageGpu(VansGraphics::VansVKDevice& device, const char* project);
