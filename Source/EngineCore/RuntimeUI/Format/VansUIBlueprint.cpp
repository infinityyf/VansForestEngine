#include "VansUIBlueprint.h"
#include "VansUIValues.h"

#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace VansRuntime
{
    namespace
    {
        using Kind = VansUIKind;
        using namespace VansUIValues;
        constexpr std::string_view tags[] = {
            "UserControl", "Grid", "StackPanel", "Canvas", "Viewbox", "Border", "TextBlock", "Button", "Image",
            "ContentPresenter", "Rectangle", "Ellipse", "Path", "TextBox", "PasswordBox", "ScrollViewer",
            "ToggleButton", "Slider", "ProgressBar",
            "ResourceDictionary", "Color", "FontFamily", "Double", "Thickness", "SolidColorBrush", "Style",
            "Setter", "Trigger", "ControlTemplate", "ColumnDefinition", "RowDefinition",
            "EllipseGeometry", "RotateTransform", "ScaleTransform", "LinearGradientBrush", "GradientStop",
            "Grid.Resources", "Grid.RowDefinitions", "Grid.ColumnDefinitions", "Grid.Clip", "Grid.RenderTransform",
            "Canvas.RenderTransform", "Button.Template", "ControlTemplate.Triggers", "Setter.Value",
            "Path.Fill", "Rectangle.Fill"
        };
        static_assert(std::size(tags) == static_cast<size_t>(Kind::Count));

        bool OneOf(std::string_view name, std::initializer_list<std::string_view> list)
        {
            return std::find(list.begin(), list.end(), name) != list.end();
        }

        // 编译器与二进制读取共用结构约束，避免静默跳过错误的属性元素。
        bool ChildOf(Kind parent, Kind child)
        {
            const bool visual = child <= Kind::ProgressBar;
            switch (parent)
            {
            case Kind::Grid: return visual || (child >= Kind::GridResources && child <= Kind::GridRenderTransform);
            case Kind::Canvas: return visual || child == Kind::CanvasRenderTransform;
            case Kind::Button:
            case Kind::ToggleButton: return visual || child == Kind::ButtonTemplate;
            case Kind::StackPanel:
            case Kind::UserControl:
            case Kind::Border:
            case Kind::ScrollViewer:
            case Kind::Viewbox: return visual;
            case Kind::GridResources:
            case Kind::ResourceDictionary: return child >= Kind::Color && child <= Kind::Style;
            case Kind::GridRowDefinitions: return child == Kind::RowDefinition;
            case Kind::GridColumnDefinitions: return child == Kind::ColumnDefinition;
            case Kind::GridClip: return child == Kind::EllipseGeometry;
            case Kind::GridRenderTransform:
            case Kind::CanvasRenderTransform: return child == Kind::RotateTransform || child == Kind::ScaleTransform;
            case Kind::Style:
            case Kind::Trigger: return child == Kind::Setter;
            case Kind::Setter: return child == Kind::SetterValue;
            case Kind::SetterValue:
            case Kind::ButtonTemplate: return child == Kind::ControlTemplate;
            case Kind::ControlTemplate: return child == Kind::Border || child == Kind::ControlTemplateTriggers;
            case Kind::ControlTemplateTriggers: return child == Kind::Trigger;
            case Kind::Rectangle: return child == Kind::RectangleFill;
            case Kind::Path: return child == Kind::PathFill;
            case Kind::PathFill:
            case Kind::RectangleFill: return child == Kind::LinearGradientBrush;
            case Kind::LinearGradientBrush: return child == Kind::GradientStop;
            default: return false;
            }
        }

        bool Attribute(Kind kind, std::string_view key, std::string_view value)
        {
            std::string_view arg;
            if (!value.empty() && value.front() == '{')
            {
                if (Extension(value, "{fe:Bind ", arg))
                {
                    if (kind == Kind::Setter && key == "Value") return true;
                    if (key == "Text") return kind == Kind::TextBlock || kind == Kind::TextBox || kind == Kind::PasswordBox;
                    if (key == "Content") return kind == Kind::Button || kind == Kind::ToggleButton;
                    if (key == "Value") return kind == Kind::ProgressBar || kind == Kind::Slider;
                    if (key == "IsChecked") return kind == Kind::ToggleButton;
                    return kind <= Kind::ProgressBar && OneOf(key, {"Visibility","Opacity","Width","Height","IsEnabled"});
                }
                if (!Extension(value, "{StaticResource ", arg) && !Extension(value, "{TemplateBinding ", arg)) return false;
                return OneOf(key, {"Color","Fill","Stroke","Background","Foreground","BorderBrush",
                    "BorderThickness","FontSize","FontFamily","Padding","Margin","Style","Text",
                    "Content","Value","Visibility","Opacity","Width","Height","IsEnabled","IsChecked"});
            }
            if (OneOf(key, {"Text","Content","Value","CommandParameter"})) return true;
            if (OneOf(key, {"Name","Key","FontFamily","Source","Data","Command","TargetType","Property"}))
                return !value.empty();
            if (key == "HorizontalAlignment") return OneOf(value, {"Left","Center","Right","Stretch"});
            if (key == "VerticalAlignment") return OneOf(value, {"Top","Center","Bottom","Stretch"});
            if (key == "Orientation") return OneOf(value, {"Vertical","Horizontal"});
            if (key == "TextWrapping") return OneOf(value, {"Wrap","NoWrap"});
            if (key == "TextAlignment") return OneOf(value, {"Center","Left","Right"});
            if (key == "Visibility") return OneOf(value, {"Visible","Hidden","Collapsed"});
            if (key == "Stretch") return OneOf(value, {"Uniform","UniformToFill","None","Fill"});
            if (key == "FontWeight") return OneOf(value, {"Normal","Bold","SemiBold"});
            if (key == "MappingMode") return OneOf(value, {"Absolute","RelativeToBoundingBox"});
            if (key == "Cursor") return OneOf(value, {"Arrow","Hand","IBeam"});
            if (OneOf(key, {"IsHitTestVisible","IsEnabled","IsChecked","ClipToBounds","Focusable"}))
                return OneOf(value, {"True","False","true","false"});
            if (OneOf(key, {"Foreground","Background","Fill","Stroke","BorderBrush","Color"}))
            {
                std::uint32_t color;
                return Color(value, color);
            }
            float values[4]{}, number;
            if (OneOf(key, {"Margin","Padding","BorderThickness","CornerRadius"}))
            {
                const auto count = Numbers(value, values);
                return count == 1 || count == 2 || count == 4;
            }
            if (OneOf(key, {"Center","StartPoint","EndPoint","RenderTransformOrigin"}))
                return Numbers(value, values) == 2;
            if (key == "Width" || key == "Height")
            {
                if (value == "Auto") return true;
                if ((kind == Kind::ColumnDefinition || kind == Kind::RowDefinition)
                    && !value.empty() && value.back() == '*')
                {
                    value.remove_suffix(1);
                    if (value.empty()) return true;
                }
                return Float(value, number) && number >= 0;
            }
            if (OneOf(key, {"Grid.Row","Grid.Column","TabIndex","MaxLength"}))
                return Float(value, number) && number >= 0 && number < 65536 && std::floor(number) == number;
            if (OneOf(key, {"MinWidth","MinHeight","MaxWidth","MaxHeight","StrokeThickness","FontSize","LineHeight","RadiusX","RadiusY"}))
                return Float(value, number) && number >= 0;
            return OneOf(key, {"Opacity","Canvas.Left","Canvas.Top","Angle","CenterX","CenterY","ScaleX",
                "ScaleY","Offset","Minimum","Maximum"}) && Float(value, number);
        }

        constexpr std::string_view magic("FUIB\x01\x00\x00\x00", 8);
        std::uint32_t Checksum(std::string_view bytes)
        {
            std::uint32_t hash = 2166136261u;
            for (unsigned char c : bytes) hash = (hash ^ c) * 16777619u;
            return hash;
        }

        struct VansUIReader
        {
            std::string_view bytes;

            bool Read(std::uint32_t& out)
            {
                if (bytes.size() < 4) return false;
                out = 0;
                for (int i = 0; i < 4; ++i)
                    out |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << (8 * i);
                bytes.remove_prefix(4);
                return true;
            }

            bool Read(std::string& out)
            {
                std::uint32_t length;
                if (!Read(length) || length > bytes.size()) return false;
                out.assign(bytes.data(), length);
                bytes.remove_prefix(length);
                return out.find('\0') == std::string::npos;
            }
        };
    }

    VansUIKind VansUIBlueprint::ParseKind(std::string_view tag)
    {
        return static_cast<Kind>(std::find(std::begin(tags), std::end(tags), tag) - std::begin(tags));
    }

    std::string_view VansUIBlueprint::Tag(VansUIKind kind)
    {
        return kind < Kind::Count ? tags[static_cast<size_t>(kind)] : std::string_view{};
    }

    std::string_view VansUIRecord::Find(std::string_view name) const
    {
        for (const auto& attribute : attributes)
            if (attribute.name == name) return attribute.value;
        return {};
    }

    bool VansUIBlueprint::Link(std::string& error)
    {
        error.clear();
        images.clear();
        if (nodes.empty() || nodes.size() > MaxNodes)
        {
            error = "UI invalid document size";
            return false;
        }
        std::vector<std::uint32_t> chain;
        std::vector<std::unordered_set<std::string_view>> scopes(1);
        std::unordered_set<std::string_view> uniqueImages;
        auto pop = [&](std::uint32_t end)
        {
            auto& parent = nodes[chain.back()];
            parent.end = end;
            if (parent.kind == Kind::ControlTemplate) scopes.pop_back();
            chain.pop_back();
        };
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
        {
            auto& n = nodes[i];
            const auto fail = [&](std::string message)
            {
                error = "UI " + std::to_string(n.line) + ":" + std::to_string(n.column) + " <"
                    + std::string(Tag(n.kind)) + "> " + message;
                return false;
            };
            while (!chain.empty() && chain.back() != n.parent) pop(i);
            if ((i == 0 && n.parent != VansUIRecord::NoParent) || (i && chain.empty()) ||
                chain.size() >= MaxDepth || n.kind >= Kind::Count || n.attributes.size() > MaxAttributes)
                return fail("Invalid hierarchy");
            if (i == 0 && n.kind > Kind::ResourceDictionary)
                return fail("Expected a visual root or ResourceDictionary");
            if (i && !ChildOf(nodes[n.parent].kind,n.kind))
                return fail("Unexpected child of " + std::string(Tag(nodes[n.parent].kind)));
            chain.push_back(i);
            if (n.kind == Kind::ControlTemplate) scopes.emplace_back();
            for (size_t k = 0; k < n.attributes.size(); ++k)
            {
                const auto& a = n.attributes[k];
                if (!Attribute(n.kind, a.name, a.value)) return fail("Unsupported or invalid " + a.name + "=" + a.value);
                for (size_t p = 0; p < k; ++p)
                    if (n.attributes[p].name == a.name) return fail("Duplicate " + a.name);
                if (a.name == "Name" && !scopes.back().insert(a.value).second)
                    return fail("Duplicate name " + a.value);
                if (a.name == "Source" && uniqueImages.insert(a.value).second)
                    images.push_back(a.value);
            }
            if ((n.kind == Kind::Setter || n.kind == Kind::Trigger) && n.Find("Property").empty())
                return fail("Missing Property");
            if (n.kind == Kind::Setter && !n.Find("Value").empty() &&
                !Attribute(Kind::UserControl, n.Find("Property"), n.Find("Value")))
                return fail("Invalid setter for " + std::string(n.Find("Property")));
        }
        while (!chain.empty()) pop(static_cast<std::uint32_t>(nodes.size()));
        return true;
    }

    bool VansUIBlueprint::Encode(std::string& output, std::string& error) const
    {
        error.clear();
        std::string bytes(magic);
        auto number = [&](std::uint32_t v)
        {
            for (unsigned i = 0; i < 4; ++i) bytes.push_back(static_cast<char>(v >> (i * 8)));
        };
        auto string = [&](const std::string& v)
        {
            number(static_cast<std::uint32_t>(v.size()));
            bytes += v;
        };
        number(static_cast<std::uint32_t>(nodes.size()));
        for (const auto& n : nodes)
        {
            number(static_cast<std::uint32_t>(n.kind));
            number(n.parent);
            number(n.line);
            number(n.column);
            number(static_cast<std::uint32_t>(n.attributes.size()));
            for (const auto& a : n.attributes)
            {
                string(a.name);
                string(a.value);
            }
            string(n.text);
            if (bytes.size() > MaxBytes - 4)
            {
                error = "UI binary exceeds size limit";
                return false;
            }
        }
        number(Checksum(bytes));
        output.swap(bytes);
        return true;
    }

    bool VansUIBlueprint::Decode(std::string_view bytes, VansUIBlueprint& result, std::string& error)
    {
        error = "Invalid UI binary header or checksum";
        if (bytes.size() > MaxBytes || bytes.size() < 16 || bytes.substr(0, magic.size()) != magic)
            return false;
        VansUIReader trailer{bytes.substr(bytes.size() - 4)};
        bytes.remove_suffix(4);
        std::uint32_t checksum, count;
        if (!trailer.Read(checksum) || Checksum(bytes) != checksum) return false;
        VansUIReader reader{bytes.substr(magic.size())};
        error = "Invalid UI binary record";
        if (!reader.Read(count) || count > MaxNodes || count > reader.bytes.size() / 24) return false;
        VansUIBlueprint candidate;
        candidate.nodes.resize(count);
        for (auto& node : candidate.nodes)
        {
            std::uint32_t type, attributes;
            if (!reader.Read(type) || type >= static_cast<std::uint32_t>(Kind::Count) ||
                !reader.Read(node.parent) || !reader.Read(node.line) || !reader.Read(node.column) ||
                !reader.Read(attributes) || attributes > MaxAttributes) return false;
            node.kind = static_cast<Kind>(type);
            node.attributes.resize(attributes);
            for (auto& a : node.attributes)
                if (!reader.Read(a.name) || !reader.Read(a.value)) return false;
            if (!reader.Read(node.text)) return false;
        }
        if (!reader.bytes.empty() || !candidate.Link(error)) return false;
        result = std::move(candidate);
        return true;
    }
}
