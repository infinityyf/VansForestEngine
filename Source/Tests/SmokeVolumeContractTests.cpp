#include "../EngineCore/AssetCore/VansSparseVolume.h"
#include "../EngineCore/RenderCore/VolumeCore/VansSmokeLod.h"
#include "../EngineCore/EditorCore/VansEditorPropertyDescriptorRegistry.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
void Check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

namespace Math
{
using namespace glm;
// Run exactly the reconstruction used by the shader against analytic references.
#include "../../EngineAssets/Shaders/Smoke/SmokeMomentMath.glsl"
}

glm::vec4 Powers(float z) { return {z,z*z,z*z*z,z*z*z*z}; }

void TestVisibility()
{
    using Math::SmokePrefix;
    const auto two=(Powers(-.25f)+Powers(.25f))*.5f;
    for (int k=0;k<3;++k)
    {
        float t=std::exp(-std::log(4.f)*SmokePrefix(two,(k-1)*.5f));
        Check(std::abs(t-std::ldexp(1.f,-k))<.0001f,"Two-layer transmittance mismatch");
    }
    Check(SmokePrefix(Powers(.2f),.19f)==0 && SmokePrefix(Powers(.2f),.21f)==1,
        "Coincident smoke planes should have one transition");
    const auto gap=(Powers(-.001f)+Powers(.001f))*.5f;
    Check(std::abs(SmokePrefix(gap,0.f)-.5f)<.0001f,"Narrow gap disappeared");

    // Uniform column, 1.28 metres within a 64 metre light volume.
    glm::vec4 m{};
    constexpr float center=.08f,halfWidth=.02f;
    for (int i=0;i<128;++i) m+=Powers(center+halfWidth*((i+.5f)/64.f-1.f))/128.f;
    float worst=0,previous=0,largest=0;
    for (int i=0;i<=256;++i)
    {
        const float x=i/256.f;
        const float v=SmokePrefix(m,center+halfWidth*(2*x-1));
        Check(v>=0 && v<=1,"Reconstructed optical depth outside [0,1]");
        worst=std::max(worst,std::abs(std::exp(-2*v)-std::exp(-2*x)));
        largest=std::max(largest,std::abs(v-previous));
        previous=v;
    }
    std::cout << "[Smoke] thin sheets 1/0.5/0.25, uniform max transmittance error=" << worst
              << ", largest prefix step=" << largest << '\n';
    Check(worst<.15f && largest<.15f,"Continuous density collapsed into thin sheets");
    // Two distributions have identical moments through degree four and
    // different true prefixes. Prevent tests from claiming exact visibility.
    glm::vec4 even{},odd{};
    constexpr int c[]={1,5,10,10,5,1};
    for (int i=0;i<6;++i)
        (i%2?odd:even)+=Powers((2*i-5)*.125f)*(c[i]/16.f);
    Check(even==odd && SmokePrefix(even,0)==SmokePrefix(odd,0),"Equal moment reference changed");
    std::cout << "[Smoke] same moments: exact prefixes=0.6875/0.3125, estimate="
              << SmokePrefix(even,0) << '\n';
}

void TestSmokeLod()
{
    using namespace VansGraphics::SmokeLod;
    const glm::mat4 identity(1.f);
    const glm::vec4 sphere(0,0,-100,2);
    const glm::vec2 fullHD(1920,1080);
    const auto ortho=PixelsPerMeter(identity,fullHD,sphere);
    Check(ortho==960.f,"Orthographic demand must not decay with distance");
    glm::mat4 perspective(1.f);
    perspective[2][3]=-1.f;
    perspective[3][3]=0.f;
    const auto ppm=PixelsPerMeter(perspective,fullHD,sphere);
    Check(ppm>9.f && ppm<10.f && PixelsPerMeter(perspective,2.f*fullHD,sphere)==2.f*ppm,
        "Projected demand should scale with viewport");
    Check(std::isinf(PixelsPerMeter(perspective,fullHD,glm::vec4(0,0,-1,2))),
        "Eye crossing must preserve detail");
    const glm::uvec3 grid(64);
    Check(SubpixelCells(identity,grid,5.f,false) && !SubpixelCells(identity,grid,10.f,true) &&
        SubpixelCells(identity,grid,8.f,true) && !SubpixelCells(identity,grid,8.f,false),"SVT LOD hysteresis");
    auto stretched=identity;
    stretched[2][2]=4.f;
    Check(!SubpixelCells(stretched,grid,5.f,false) && !SubpixelCells(identity,glm::uvec3(0),1.f,true),
        "Missing extents or a resolved elongated axis must preserve detail");
    Check(LocalResolution(256,20.f,0)==64 && LocalResolution(256,52.f,128)==128 &&
        LocalResolution(256,52.f,256)==256 && LocalResolution(256,65.f,128)==256,
        "Local smoke shadow pitch and hysteresis");
    Check(CanAverageDensity(6.f,.018f,{}) && !CanAverageDensity(6.f,8.f,{}) &&
        !CanAverageDensity(6.f,.018f,{0.f,0.f,1.f}),"Preserve dense and emissive subpixel detail");
}

void TestClip(const char* name,uint32_t count)
{
    using Clip=Vans::VansSparseVolumeClip;
    const auto path=std::filesystem::path(__FILE__).parent_path()/"Fixtures"/"Particles"/"Volumes"/name;
    std::ifstream file(path,std::ios::binary);
    Vans::VansSparseVolumeHeader h{};
    Check(bool(file.read(reinterpret_cast<char*>(&h),sizeof(h))),"Missing SVT fixture");
    const auto fileSize=std::filesystem::file_size(path);
    Check(h.frames==count && Clip::DirectoryBytes(h)>0,"Invalid fixture header");
    auto bad=h;
    bad.frames=UINT32_MAX;
    Check(!Clip::DirectoryBytes(bad),"Oversized directory accepted");
    std::vector<char> table(Clip::DirectoryBytes(h));
    Check(bool(file.read(table.data(),table.size())),"Missing table");
    Clip clip;
    Check(!clip.Parse(h,table.data(),table.size(),fileSize-1),"Truncated file accepted");
    table.front()^=1;
    Check(!clip.Parse(h,table.data(),table.size(),fileSize),"Broken directory accepted");
    table.front()^=1;
    Check(clip.Parse(h,table.data(),table.size(),fileSize),"Invalid directory");
    for (uint32_t i=0;i<h.frames;++i)
    {
        const auto& f=clip.Frame(i);
        std::vector<uint8_t> pages;
        for (uint32_t n=0;n<f.blocks;++n)
        {
            const auto& b=clip.Block(f.first+n);
            std::vector<char> compressed(b.bytes);
            Check(uint64_t(file.tellg())==b.offset && bool(file.read(compressed.data(),b.bytes)),"Unaligned range");
            std::vector<uint8_t> raw(b.unpacked);
            compressed.back()^=1;
            Check(!Clip::Decode(b,compressed.data(),b.bytes,raw.data(),raw.size()),"Invalid block CRC accepted");
            compressed.back()^=1;
            Check(Clip::Decode(b,compressed.data(),b.bytes,raw.data(),raw.size()),"Zstd decode failed");
            if (n) pages.insert(pages.end(),raw.begin(),raw.end());
        }
        Check(clip.ValidatePages(i,pages.data(),pages.size()),"Page mask mismatch");
        pages[0]^=1;
        Check(!clip.ValidatePages(i,pages.data(),pages.size()),"Broken page reference accepted");
    }
    std::cout << "[SVT] " << name << " frames=" << count << " blocks=" << h.blocks << '\n';
}
}

bool RunSmokeVolumeContracts()
{
    try
    {
        const auto source=Vans::VansEditorPropertyDescriptorRegistry::Resolve("SparseVolume","data","source");
        Check(source.IsDeclared() &&
              source.objectReferenceSlot.expectedAssetType==Vans::EditorAPI::AssetType::SparseVolume &&
              source.objectReferenceSlot.storagePolicy==Vans::ObjectReferenceStoragePolicy::GuidObject,
              "SVT inspector source must accept only volume assets and preserve GUID storage");
        TestVisibility();
        TestSmokeLod();
        TestClip("smoke.svt",30);
        TestClip("campfire.svt",24);
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "[Smoke] " << error.what() << '\n';
        return false;
    }
}
