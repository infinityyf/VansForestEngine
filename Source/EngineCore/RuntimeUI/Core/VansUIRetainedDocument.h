#pragma once
#include "../Format/VansUIBlueprint.h"
#include "../Public/VansUIDocument.h"
#include "../Public/VansUIElementHandle.h"
#include "VansUIText.h"
#include <functional>

namespace VansRuntime
{
    struct VansUITree;
    struct VansUIEnvironment
    {
        std::shared_ptr<VansUITextService> text;
        std::shared_ptr<const VansUIBlueprint> theme;
        std::function<VansUITexturePtr(const std::string&)> image;
    };

    enum class VansUIInputType { Move, Down, Up, Wheel, KeyDown, KeyUp, Text, Composition, Cancel };
    enum class VansUIKey { Unknown, Tab, Enter, Space, Escape, Left, Right, Up, Down, Home, End,
                           Backspace, DeleteKey, SelectAll, Undo, Redo, Copy, Paste, Cut };
    struct VansUIInput
    {
        VansUIInputType type;
        VansUIPoint point{};
        VansUIKey key{};
        float wheel = 0;
        bool shift = false;
        std::string text;
    };

    struct VansUIStats
    {
        std::uint64_t measured = 0, arranged = 0, frames = 0, shaped = 0;
    };

    class VansUIRetainedDocument final : public VansUIDocument
    {
    public:
        static std::shared_ptr<VansUIRetainedDocument> Create(const VansUIBlueprint& source,
            std::string path, const VansUIEnvironment& environment, std::string& error);
        ~VansUIRetainedDocument() override;
        VansUIRetainedDocument(const VansUIRetainedDocument&) = delete;
        void Close();
        void Show() override { SetVisible(true); }
        void Hide() override { SetVisible(false); }
        void SetVisible(bool visible) override;
        bool IsVisible() const override;
        void SetSize(std::uint32_t width, std::uint32_t height) override;
        void SetDataContext(VansUIViewModel* model) override;
        VansUIElementHandle FindElement(const std::string& name) override;
        const std::string& GetSourcePath() const override { return m_Path; }
        void Update(double totalTimeSeconds) override;
        VansUIFramePtr Frame() const;
        VansUIStats Stats() const;
        bool Dispatch(const VansUIInput& input);
        bool Captured() const;
        bool Focused() const;
        bool TextCaret(VansUIPoint& point) const;
        std::string Selection() const;
        bool Bounds(const std::string& name, VansUIRect& rect) const;

    private:
        VansUIRetainedDocument() = default;
        std::shared_ptr<VansUITree> m_Tree;
        std::string m_Path;
    };
}
