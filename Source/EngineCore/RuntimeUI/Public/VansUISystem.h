#pragma once
#include <string>
#include <memory>

#include "VansUIRuntimeHandles.h"

#include "VansUIDrawFrame.h"
#include "VansUIVariant.h"

namespace VansRuntime
{
    class VansUIDocument;
    class VansUIScreen;
    class VansUIViewModel;
    class VansUIScreenManager;
    struct VansUIScreenConfig;

    enum class VansUIDocumentUsage { Scene, Offscreen };

    // UI 子系统初始化描述
    struct VansUIInitDesc
    {
        uint32_t    m_Width            = 1920;
        uint32_t    m_Height           = 1080;
    };

    // 运行时 UI 子系统单例
    // 生命周期由引擎主循环管理：Initialize → Update / Render → Shutdown
    class VansUISystem
    {
    public:
        static VansUISystem& Get();

        // ── 生命周期 ───────────────────────────────────────────────

        // 在引擎 Vulkan 设备创建完成后、场景加载前调用
        bool Initialize(const VansUIInitDesc& desc);


        // 项目配置资产发布到内存仓库后显式应用全局主题。
        // UI 核心初始化与项目资产绑定是两个独立生命周期阶段。
        bool ApplyGlobalThemeFromMemory(std::string& error);

        // 在场景卸载完成后、VansVKDevice 销毁前调用
        void Shutdown();


        // ── 每帧接口 ──────────────────────────────────────────────

        // 在 VansInputManager::Update() 之后、场景渲染之前调用
        // 负责投递输入事件、推进动画、刷新绑定
        void Update(float deltaTime);

        // ── 文档管理 ──────────────────────────────────────────────

        // UI document and screen assets are resolved from the project memory repository by GUID.
        std::shared_ptr<VansUIDocument> LoadDocument(const std::string& xamlAssetGuid,
            VansUIDocumentUsage usage = VansUIDocumentUsage::Scene, const VansUIScreenConfig* config = nullptr);
        std::shared_ptr<VansUIScreen> LoadScreenPreview(const std::string& screenAssetGuid);
        std::shared_ptr<VansUIScreen> LoadScreen(const std::string& screenAssetGuid);
        std::shared_ptr<VansUIScreen> LoadScreen(const std::string& screenAssetGuid,
                                                 std::shared_ptr<VansUIViewModel> vm);
        bool PreloadScreen(const std::string& screenAssetGuid);
        void ReleaseScreen(const std::string& screenAssetGuid);
        std::shared_ptr<VansUIScreen> ReloadScreen(const std::string& screenAssetGuid,
                                                   std::shared_ptr<VansUIViewModel> vm = nullptr);
        void CloseScreen(VansUIHandleId screenId);
        void CloseScreenByName(const std::string& name);

        void UnloadDocument(const std::shared_ptr<VansUIDocument>& document);

        // ── 窗口尺寸 ──────────────────────────────────────────────

        // 窗口 Resize 时调用，通知所有 Document 更新 View 尺寸
        void SetScreenSize(uint32_t width, uint32_t height);

        // 每帧由 SceneWindow 调用，告知场景图像在屏幕空间的位置和尺寸，
        // 原始窗口坐标映射到最终场景输出，空场景也可用。
        void SetSceneViewport(float screenX, float screenY, float screenW, float screenH);
        bool TransformMouseToView(double rawX, double rawY,
                                  double& outX, double& outY) const;
        bool GetViewSize(double& outW, double& outH) const;

        // ── ScreenManager ─────────────────────────────────────────

        VansUIScreenManager& GetScreenManager();

        // ── 输入捕获状态（供 Gameplay 层判断是否屏蔽角色输入） ────

        bool WantsMouse()    const;
        bool WantsKeyboard() const;
        bool WantsTextInput() const;

        // ── 调试 ──────────────────────────────────────────────────

        bool IsInitialized() const;
        // 主线程可在打开预览失败时读取具体的资产 GUID 和构造诊断。
        std::string LastDocumentError() const;

        // 主线程在提交场景帧时复制共享引用。渲染线程只读绘制数据。
        void CollectFrames(VansUIFrameList& output) const;
        // Retained screen-space draw list. The owner is the script session generation.
        bool CanvasImage(VansUIHandleId owner, const std::string& key, uint32_t width, uint32_t height,
            const std::string& encoded);
        bool SubmitCanvas(VansUIHandleId owner, const VansUIVariantArray& items);
        void RemoveCanvas(VansUIHandleId owner);
        static VansUIFramePtr PreparePreview(const std::shared_ptr<VansUIDocument>& document,
                                             uint32_t width, uint32_t height, double time);

    private:
        VansUISystem() = default;
        ~VansUISystem() = default;
        VansUISystem(const VansUISystem&) = delete;
        VansUISystem& operator=(const VansUISystem&) = delete;

        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };

} // namespace VansRuntime
