#pragma once
#include <glm/glm.hpp>
#include <cmath>
// C++ 依赖留在 CPU 入口；Shader 依赖扫描只读取共享数学定义。
#include "../../../../EngineAssets/Shaders/GI/GIProbeFrustum.h"
