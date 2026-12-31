#pragma once
#include <array>
#include <string>

namespace Vans
{
struct VansSceneSparseVolumeConfig
{
    std::string source;
    bool enabled=true, playing=true, loop=true, nearMedia=false, castSmokeShadow=true;
    float timeSeconds=0.f, playbackRate=1.f;
    int firstFrame=0, lastFrame=-1;
    float extinctionPerMeter=3.f, anisotropy=.15f, stepVoxels=.8f;
    std::array<float,3> albedo{.83f,.85f,.87f};
    std::array<float,3> emission{0.f,0.f,0.f};
    float emissionPower=1.f;
};
}
