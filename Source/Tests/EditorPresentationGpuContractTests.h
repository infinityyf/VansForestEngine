#pragma once

bool RunEditorPresentationGpuContractTests();
bool RunRenderProxyLifecycleGpuContractTests(const char* projectPath);
bool RunSurfaceRippleGpuContractTests(const char* projectPath);
bool RunMainCameraCullingGpuContractTests(const char* projectPath, const char* routePath);
bool RunEditorFrameFailureGpuContractTests();
bool RunEditorTimelineDomainsGpuContractTests();
bool RunEditorTimelineAssetsGpuContractTests();
bool RunEditorTimelineControlGpuContractTests();
bool RunEditorAnimationScenePreviewGpuContractTests();
