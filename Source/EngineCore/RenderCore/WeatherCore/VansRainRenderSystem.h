#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan.h>
#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKImage.h"

namespace VansGraphics
{
class VansScene;
class VansVKCommandBuffer;
class VansGraphicsShader;
class VansComputeShader;
struct GlobalStateData;
struct VansSurfaceWeatherFrameData;

// RenderThread-owned rain presentation. Weather scalar evolution remains in
// WeatherCore; this object owns only scene-persistent Vulkan descriptors.
class VansRainRenderSystem final
{
public:
	VansRainRenderSystem() = default;
	~VansRainRenderSystem();
	VansRainRenderSystem(const VansRainRenderSystem&) = delete;
	VansRainRenderSystem& operator=(const VansRainRenderSystem&) = delete;

	bool Initialize(VansScene& scene);
	bool RebindSceneTextures();
	bool SelectFrameDescriptorSets(VkDescriptorSet globalSet,
		std::uint32_t frameSlot, std::uint32_t gbufferTargetSlot);
	void Shutdown();
	void GenerateSurfaceRipple(VansVKCommandBuffer& commandBuffer, const VansSurfaceWeatherFrameData& weather);
	bool Render(VansVKCommandBuffer& commandBuffer, GlobalStateData& globalState,
		VansGraphicsShader* streak = nullptr, VansGraphicsShader* splash = nullptr);
	bool RecordSource(VansVKCommandBuffer& commandBuffer, GlobalStateData& globalState,
		std::uint32_t firstToken, std::uint32_t sourceMode,const VkRect2D& region);
	VansVKImage* GetSurfaceRippleImage() { return m_SurfaceRippleImage.HasResources() ? &m_SurfaceRippleImage : nullptr; }

	static constexpr std::uint32_t RainLayerCount = 4;
	static constexpr std::uint32_t DoubleConeSegments = 64;
	static constexpr std::uint32_t MaximumSplashCount = 512;
	static constexpr std::uint32_t StreakPrimitiveCount = DoubleConeSegments * 2u;
	static constexpr std::uint32_t SourcePrimitiveCount = StreakPrimitiveCount + MaximumSplashCount * 2u;

private:
	VansScene* m_Scene = nullptr;
	VansGraphicsShader* m_StreakShader = nullptr;
	VansGraphicsShader* m_SplashShader = nullptr;
	VansGraphicsShader* m_StreakSourceShader = nullptr;
	VansGraphicsShader* m_SplashSourceShader = nullptr;
	VansComputeShader* m_SurfaceRippleShader = nullptr;
	VkDescriptorSetLayout m_PassLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_SurfaceRippleLayout = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> m_PassSets;
	std::array<std::uint32_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_PassTargetSlots{};
	std::array<std::uint64_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_PassTargetGenerations{};
	std::vector<VkDescriptorSet> m_SurfaceRippleSets;
	std::vector<VkDescriptorSetLayout> m_Layouts;
	std::vector<VkDescriptorSet> m_Sets;
	VansVKImage m_SurfaceRippleImage;
	// 16×16 个雨滴种子的圆环波带需要至少约两个纹素，避免生成阶段欠采样。
	static constexpr std::uint32_t SurfaceRippleResolution = 1024;
};
}
