#pragma once

#include <filesystem>

bool RunNavigationAIContractTests();
bool RunNavigationSourceCaptureContractTests();
bool RunNavigationSceneAudit(const std::filesystem::path& root, const std::filesystem::path& report, bool officePhysicsProbe = false);
bool RunCrowdContactContractTests();
bool RunCrowdSceneMovementContract(const std::filesystem::path& scene);
bool RunDustV3NavigationContractTests(const std::filesystem::path& root);

namespace VansGraphics { class VansAnimationNode; }
bool RunDemoHallNavigationContractTests(const std::filesystem::path& root,
    VansGraphics::VansAnimationNode* whisperAnimation = nullptr);
