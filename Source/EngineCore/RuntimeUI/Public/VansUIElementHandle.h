#pragma once
#include <string>
#include <functional>
#include <memory>
#include <cstdint>

namespace VansRuntime
{
    // 对 XAML 中单个控件的轻量访问句柄（弱引用语义）
    // 通过 VansUIDocument::FindElement 获取
    // 句柄在所属 Document 被销毁后自动失效（IsValid() 返回 false）
    class VansUIElementHandle
    {
    public:
        VansUIElementHandle() = default;

        // 句柄是否仍然有效
        bool IsValid() const;

        // ── 文本 ──────────────────────────────────────────────────

        void        SetText(const std::string& text);
        std::string GetText() const;

        // ── 可见性 ────────────────────────────────────────────────

        void SetVisible(bool visible);
        bool IsVisible() const;

        // ── 事件绑定 ──────────────────────────────────────────────

        // 绑定点击回调（Button / Hyperlink 等可点击控件）
        void BindClick(std::function<void()> callback);

        // ── 属性设置 ──────────────────────────────────────────────

        // 字符串属性入口：Text/Visible/Opacity、Canvas.Left/Top、Width/Height、
        // TranslateX/Y 和 Rotation（度）。旋转会复用 XAML 的 RotateTransform，
        // 保留其旋转中心；没有该变换时按 RenderTransformOrigin 旋转。
        // 未知/不适用属性或非法值返回 false，不修改控件；Width/Height、Canvas.Left/Top 的 auto 保留自动布局。
        bool SetProperty(const std::string& property, const std::string& value);
		bool TryGetProperty(const std::string& property, std::string& value) const;

    private:
        // 文档重载创建新树。树内槽位固定，旧句柄不会命中新树同名控件。
        std::weak_ptr<struct VansUITree> m_Tree;
        std::uint32_t m_Index = UINT32_MAX;
        std::shared_ptr<struct VansUITree> Lock() const;
        friend class VansUIRetainedDocument;
    };

} // namespace VansRuntime
