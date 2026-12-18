#pragma once
#include "VansUIRetainedDocument.h"
#include "../Public/VansUIViewModel.h"
#include "../Format/VansUIValues.h"
#include <unordered_map>
#include <limits>

namespace VansRuntime
{
    using VansUIIndex = std::uint32_t;
    constexpr VansUIIndex kNoUI = UINT32_MAX;
    constexpr float kUIAuto = std::numeric_limits<float>::quiet_NaN();
    constexpr float kUIUnlimited = 1e7f;

    enum class VansUIVisibility { Visible, Hidden, Collapsed };
    enum class VansUIAlign { Start, Center, End, Stretch };
    enum class VansUIStretch { Uniform, UniformToFill, Fill, None };
    struct VansUIEdges
    {
        float left = 0, top = 0, right = 0, bottom = 0;
        float Width() const { return left+right; }
        float Height() const { return top+bottom; }
    };
    struct VansUITrack
    {
        float size = kUIAuto, weight = 0, extent = 0, offset = 0;
    };
    struct VansUIGradient
    {
        VansUIPoint start, end;
        bool absolute = false;
        std::vector<std::pair<float,std::uint32_t>> stops;
    };
    struct VansUIBrushes
    {
        std::uint32_t background = 0, foreground = 0xff000000, border = 0;
        float opacity = 1;
    };
    struct VansUITrigger
    {
        enum class VansUICondition { Hover, Focus, Pressed, Enabled, Checked } condition;
        bool when;
        std::string property;
        std::uint32_t color = 0;
        float opacity = 1;
    };

    struct VansUIEdit
    {
        size_t cursor = 0, anchor = 0, maxLength = 65535;
        std::vector<size_t> offsets;
        std::string composition;
        std::vector<std::string> undo, redo;
        float offset = 0;
    };

    struct VansUINode
    {
        VansUIKind kind{};
        VansUIIndex parent = kNoUI, end = 0;
        std::string name, text, path;
        VansUIFont font;
        VansUIVisibility visibility = VansUIVisibility::Visible;
        VansUIAlign horizontal = VansUIAlign::Stretch, vertical = VansUIAlign::Stretch;
        VansUIStretch stretch = VansUIStretch::Uniform;
        float left = kUIAuto, top = kUIAuto, width = kUIAuto, height = kUIAuto;
        float minWidth = 0, minHeight = 0, maxWidth = kUIUnlimited, maxHeight = kUIUnlimited;
        float dx = 0, dy = 0, angle = 0, sx = 1, sy = 1;
        VansUIPoint origin{}, center{};
        VansUIEdges margin, padding, border, corners;
        VansUIBrushes brushes;
        std::vector<VansUITrigger> triggers;
        std::unique_ptr<VansUIGradient> gradient;
        std::uint32_t stroke = 0;
        float thickness = 1;
        VansUITexturePtr texture, outline;
        VansUIRect textureBox;
        std::shared_ptr<const VansUITextLayout> layout;
        float textWidth = -1, textScale = 0;
        std::vector<VansUITrack> rows, columns;
        int row = 0, column = 0, tab = 0;
        bool across = false, clip = false, ellipseClip = false;
        VansUIRect ellipse;
        bool enabled = true, commandEnabled = true, hit = true, focusable = false;
        bool checked = false, visualContent = false;
        float minimum = 0, maximum = 100, value = 0, scroll = 0, overflow = 0;
        std::unique_ptr<VansUIEdit> edit;
        std::vector<std::string> commands;
        std::string command, parameter;
        std::vector<std::function<void()>> clicks;

        bool dirty = true;
        VansUIPoint constraint{}, desired{};
        VansUIRect box;
        VansUITransform transform;

        bool Button() const { return kind == VansUIKind::Button || kind == VansUIKind::ToggleButton; }
        bool Text() const { return kind == VansUIKind::TextBlock || edit || (Button() && !visualContent); }
        bool Interactive() const { return focusable || Button() || edit || kind == VansUIKind::Slider; }
        bool Enabled() const { return enabled && commandEnabled; }
        VansUIEdges Insets() const
        {
            return {border.left+padding.left, border.top+padding.top, border.right+padding.right, border.bottom+padding.bottom};
        }
    };

    struct VansUIPlane
    {
        float a,b,c;
        float Distance(const VansUIVertex& v) const { return a*v.x+b*v.y+c; }
    };

    struct VansUITree : std::enable_shared_from_this<VansUITree>
    {
        std::vector<VansUINode> nodes;
        std::unordered_map<std::string, VansUIIndex> names;
        std::unordered_multimap<std::string, std::pair<VansUIIndex,std::string>> bindings;
        std::vector<VansUIIndex> navigation;
        std::shared_ptr<VansUITextService> text;
        VansUIViewModel* model = nullptr;
        std::weak_ptr<const bool> modelLife;
        std::uint64_t subscription = 0;
        bool closed = false, visible = false, arrange = true, paint = true;
        std::uint32_t width = 1920, height = 1080;
        VansUIIndex hover = kNoUI, capture = kNoUI, focus = kNoUI, pressed = kNoUI;
        VansUIKey held{};
        VansUIFramePtr frame;
        // 主线程复用几何和裁剪空间。在途帧、预览和持有旧帧的调用方始终持有强引用。
        std::shared_ptr<VansUIDrawFrame> framePool[4];
        std::vector<VansUIPlane> clipPlanes;
        std::vector<VansUIVertex> polygon, scratch;
        VansUIStats stats;

        bool Instantiate(const VansUIBlueprint&, const VansUIEnvironment&, std::string& error);
        void SetModel(VansUIViewModel*);
        void Changed(const std::string&);
        void Activate(VansUIIndex);
        void Dirty(VansUIIndex i);
        bool Set(VansUIIndex i, std::string_view name, const std::string& value);
        bool Get(VansUIIndex i, std::string_view name, std::string& value) const;
        bool Active(VansUIIndex i) const;
        void ResetInput();
        bool Route(const VansUIInput&);
        bool Edit(VansUINode&, const VansUIInput&);
        VansUIIndex Hit(VansUIPoint point, bool scroll = false) const;
        void Layout();
        void Measure(VansUIIndex, VansUIPoint);
        void Arrange(VansUIIndex, VansUIRect, VansUITransform);
        void Shape(VansUINode&, float width, float scale);
        void Paint();
        VansUIBrushes Colors(VansUIIndex i) const;
    };

    bool BuildVansUIPath(VansUINode& node, std::string& error);
}
