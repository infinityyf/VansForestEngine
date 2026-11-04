#pragma once

#include <array>
#include <string>

namespace VansEngine
{
struct VansClothSimulationBakeSettings
{
    float triangleRatio=.25f;
    float maximumErrorMeters=.002f;
};

// 组件只保存布料响应；环境重力、天气风与共享时钟由 Scene 输入。
struct VansClothSettings
{
    float massPerArea = 0.2f;
    float stretchStiffness = 1.0f;
    float shearStiffness = 1.0f;
    float bendStiffness = 0.5f;
    float damping = 0.1f;
    float gravityScale = 1.0f;
    float convergenceFrequencyHz = 1920.0f; // 约束收敛质量，不改变共享固定时钟及碰撞采样下限。
    float thickness = 0.003f;
    float friction = 0.3f;
    float selfCollisionDistance = 0.0f;
    float selfCollisionStiffness = 0.8f;
    float dragCoefficient = 0.4f;
    float liftCoefficient = 0.1f;
    float teleportDistance = 1.0f;
    float teleportAngleDegrees = 90.0f;
};

struct VansClothScalarField
{
    const char* section;
    const char* name;
    float VansClothSettings::*member;
    float minimum;
    float maximum;
    bool minimumExclusive;
};

const std::array<VansClothScalarField, 15>& VansClothScalarFields();
bool operator==(const VansClothSettings& a,const VansClothSettings& b);
bool operator!=(const VansClothSettings& a,const VansClothSettings& b);
bool VansValidateClothSettings(const VansClothSettings& settings, std::string& error);
}
