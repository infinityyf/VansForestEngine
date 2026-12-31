#pragma once
#include <string>
namespace VansGraphics { class VansVKDevice; }
bool TestClothKernel(const std::string& output,const std::string& cases);
bool TestClothSourcePhysics(const std::string& projectRoot,const std::string& nativeReports,
    const std::string& placementPath,const std::string& outputPath,unsigned frames,bool captureProfile=true,
    const std::string& prefabOverride={});
bool TestClothSourceBake(const std::string& projectRoot,const std::string& nativeReports,
    const std::string& outputPath,float triangleRatio,float maximumErrorMeters);
void TestClothMeshImportGpu(VansGraphics::VansVKDevice& device, const std::string& sourcePath,
    const std::string& reportPath);
void TestHangingClothSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory, bool play,
    const std::string& optionsPath = {});
void TestClothEditorPlayGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory, bool play);
void TestClothWorkloadGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory, const std::string& optionsPath);
