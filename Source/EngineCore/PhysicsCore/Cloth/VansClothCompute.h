#pragma once

namespace VansEngine
{
enum class ClothComputeMode { Auto, Scalar };

struct ClothComputeSelection
{
    ClothComputeMode mode;
    bool compiled;
    bool simd;
    const char* kernel;
    const char* reason;
};

// 进程默认 Auto。主线程在帧分发前快照一次，切换不改变在途作业和资产。
void SetClothComputeMode(ClothComputeMode mode);
ClothComputeSelection GetClothComputeSelection();

namespace Cloth
{
ClothComputeSelection SelectCompute(ClothComputeMode mode,bool available);
}
}
