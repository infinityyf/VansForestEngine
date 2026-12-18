#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace VansRuntime
{
    enum class VansUIKind : std::uint8_t
    {
        UserControl, Grid, StackPanel, Canvas, Viewbox, Border, TextBlock, Button, Image,
        ContentPresenter, Rectangle, Ellipse, Path, TextBox, PasswordBox, ScrollViewer,
        ToggleButton, Slider, ProgressBar,
        ResourceDictionary, Color, FontFamily, Double, Thickness, SolidColorBrush, Style,
        Setter, Trigger, ControlTemplate, ColumnDefinition, RowDefinition,
        EllipseGeometry, RotateTransform, ScaleTransform, LinearGradientBrush, GradientStop,
        GridResources, GridRowDefinitions, GridColumnDefinitions, GridClip, GridRenderTransform,
        CanvasRenderTransform, ButtonTemplate, ControlTemplateTriggers, SetterValue,
        PathFill, RectangleFill,
        Count
    };

    struct VansUIAttribute
    {
        std::string name;
        std::string value;
    };

    // 节点按深度优先排列，子树区间为 [index, end)。只持有值，不持有 XML 解析器对象。
    struct VansUIRecord
    {
        static constexpr std::uint32_t NoParent = UINT32_MAX;
        VansUIKind kind{};
        std::uint32_t parent = NoParent;
        std::uint32_t end = 0;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        std::vector<VansUIAttribute> attributes;
        std::string text;
        std::string_view Find(std::string_view name) const;
    };

    struct VansUIBlueprint
    {
        static constexpr std::uint32_t MaxNodes = 65536;
        static constexpr std::uint32_t MaxDepth = 128;
        static constexpr std::uint32_t MaxAttributes = 64;
        static constexpr std::uint32_t MaxBytes = 16u << 20;
        std::vector<VansUIRecord> nodes;
        std::vector<std::string> images;

        // 源码编译和二进制加载共用结构校验及派生索引。失败时不发布候选。
        bool Link(std::string& error);
        bool Encode(std::string& output, std::string& error) const;
        static bool Decode(std::string_view bytes, VansUIBlueprint& result, std::string& error);
        static VansUIKind ParseKind(std::string_view tag);
        static std::string_view Tag(VansUIKind kind);
    };
}
