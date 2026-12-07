#pragma once
#include <string>
namespace VansGraphics { class VansVKDevice; }
int RunHairPhysicsReplayContractTests(const char* inputPath, const char* outputDirectory);
bool RunHairPhysicsContractTests(const std::string& scenePath = {}, const std::string& modelPath = {},
    const std::string& weightReportPath = {});
void TestHairPhysicsMovementGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory);
void TestHairPhysicsAerodynamicsGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory);
void TestHairPhysicsEditorGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& artifactDirectory = {}, const std::string& scenePath = {});
void TestHairPhysicsFollowGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory);
void TestHairRenderOwnerGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory);
