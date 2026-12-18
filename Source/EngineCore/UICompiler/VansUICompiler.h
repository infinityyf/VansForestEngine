#pragma once
#include "../RuntimeUI/Format/VansUIBlueprint.h"

namespace VansRuntime
{
    class VansUICompiler final
    {
    public:
        static bool Compile(std::string_view source, VansUIBlueprint& result, std::string& error);
    };
}
