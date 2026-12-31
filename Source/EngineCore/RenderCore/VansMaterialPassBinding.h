#pragma once
#include "../AssetCore/VansShaderUsage.h"

namespace VansGraphics
{
    class VansGraphicsShader;

    // Shader-owned immutable proof. Materials and frozen frames borrow it through
    // the same scene epoch/idle retirement that protects the shader resource.
    struct VansMaterialPassBinding final
    {
        VansGraphicsShader* shader=nullptr;
        bool builtinStaticShadow=false;
        bool instancedDrawEligible=false;
        bool builtinShadowPosition=false;
    };
}
