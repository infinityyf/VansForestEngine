#include "VansUITree.h"

namespace VansRuntime
{
    namespace
    {
        using Kind = VansUIKind;
        using namespace VansUIValues;
        using Record = VansUIRecord;

        float Number(std::string_view s, float fallback = 0)
        {
            float number;
            return Float(s,number) ? number : fallback;
        }
        bool Flag(std::string_view s, bool fallback = false)
        {
            return s.empty() ? fallback : s=="True" || s=="true";
        }
        VansUIPoint Pair(std::string_view s)
        {
            float v[4]{};
            Numbers(s,v);
            return {v[0],v[1]};
        }
        VansUIEdges Edges(std::string_view s)
        {
            float v[4]{};
            auto count = Numbers(s,v);
            if (count==1) return {v[0],v[0],v[0],v[0]};
            if (count==2) return {v[0],v[1],v[0],v[1]};
            return {v[0],v[1],v[2],v[3]};
        }
        VansUIAlign Align(std::string_view s)
        {
            if (s=="Top" || s=="Left") return VansUIAlign::Start;
            if (s=="Bottom" || s=="Right") return VansUIAlign::End;
            if (s=="Center") return VansUIAlign::Center;
            return VansUIAlign::Stretch;
        }
        void CommandKeys(VansUINode& n, std::string_view explicitName)
        {
            if (!explicitName.empty()) { n.commands.emplace_back(explicitName); return; }
            auto& name = n.name;
            if (name.empty()) return;
            std::vector<std::string> bases{name};
            for (std::string suffix : {"Command","Button"})
                if (name.size()>suffix.size() && name.compare(name.size()-suffix.size(),suffix.size(),suffix)==0)
                    bases.push_back(name.substr(0,name.size()-suffix.size()));
            for (std::string prefix : {"Btn","Button"})
                if (name.size()>prefix.size() && name.compare(0,prefix.size(),prefix)==0)
                    bases.push_back(name.substr(prefix.size()));
            for (auto& base : bases)
                for (auto prefix : {"","Open","Close"})
                    for (auto suffix : {"","Command"})
                    {
                        auto key = prefix+base+suffix;
                        if (std::find(n.commands.begin(),n.commands.end(),key)==n.commands.end())
                            n.commands.push_back(std::move(key));
                    }
        }

        struct VansUIRef
        {
            const VansUIBlueprint* asset = nullptr;
            VansUIIndex index = 0;
            explicit operator bool() const { return asset != nullptr; }
            const Record* operator->() const { return &asset->nodes[index]; }
            template<class F> void Each(F f) const
            {
                if (!asset) return;
                for (VansUIIndex i=index+1; i<asset->nodes[index].end; i=asset->nodes[i].end)
                    f(VansUIRef{asset,i});
            }
            VansUIRef Child(Kind kind) const
            {
                VansUIRef result;
                Each([&](VansUIRef child) { if (child->kind == kind) result = child; });
                return result;
            }
        };

        struct VansUIBuilder
        {
            VansUITree& tree;
            const VansUIEnvironment& env;
            std::string& error;
            using Scope = std::unordered_map<std::string,VansUIRef>;
            std::vector<Scope> scopes;

            void Fail(VansUIRef r, const std::string& reason)
            {
                if (error.empty())
                    error = "UI " + std::to_string(r->line) + ":" + std::to_string(r->column) + " " + reason;
            }
            void Push(VansUIRef resources)
            {
                auto& scope = scopes.emplace_back();
                resources.Each([&](VansUIRef r) {
                    std::string key(r->Find("Key"));
                    if (key.empty() && r->kind==Kind::Style && !r->Find("TargetType").empty())
                        key = "@"+std::string(r->Find("TargetType"));
                    if (key.empty() || !scope.emplace(key,r).second) Fail(r,"Missing or duplicate resource key "+key);
                });
            }
            VansUIRef Lookup(const std::string& key)
            {
                for (auto it=scopes.rbegin(); it!=scopes.rend(); ++it)
                    if (auto found=it->find(key); found!=it->end()) return found->second;
                return {};
            }
            std::string_view Resolve(VansUIRef owner, std::string_view value)
            {
                std::string_view key;
                for (int i=0; Extension(value,"{StaticResource ",key); ++i)
                {
                    auto ref = Lookup(std::string(key));
                    if (!ref || i>=32 || ref->kind==Kind::Style)
                    {
                        Fail(owner,"Invalid or cyclic resource "+std::string(key));
                        return {};
                    }
                    value = ref->kind==Kind::SolidColorBrush ? ref->Find("Color") : Trim(ref->text);
                }
                return value;
            }
            void Template(VansUIRef t, VansUINode& n)
            {
                // 现有模板的 Border 和 ContentPresenter 合并到控件自身，保留状态触发顺序。
                auto border = t.Child(Kind::Border);
                if (!border || !border.Child(Kind::ContentPresenter) || !n.Button())
                {
                    Fail(t,"Expected button Border and ContentPresenter");
                    return;
                }
                for (const auto& a : border->attributes)
                {
                    std::string_view binding;
                    if (Extension(a.value,"{TemplateBinding ",binding))
                    {
                        if (binding!=a.name) Fail(border,"Unsupported template binding "+a.value);
                        continue;
                    }
                    auto v = Resolve(border,a.value);
                    if (a.name=="CornerRadius") n.corners = Edges(v);
                    else if (a.name=="BorderThickness") n.border = Edges(v);
                    else if (a.name=="Padding") n.padding = Edges(v);
                    else if (a.name=="Background") Color(v,n.brushes.background);
                    else if (a.name=="BorderBrush") Color(v,n.brushes.border);
                    else Fail(border,"Unsupported template property "+a.name);
                }
                t.Child(Kind::ControlTemplateTriggers).Each([&](VansUIRef trigger) {
                    using Condition = VansUITrigger::VansUICondition;
                    auto p = trigger->Find("Property");
                    VansUITrigger rule{};
                    if (p=="IsMouseOver") rule.condition = Condition::Hover;
                    else if (p=="IsKeyboardFocused") rule.condition = Condition::Focus;
                    else if (p=="IsPressed") rule.condition = Condition::Pressed;
                    else if (p=="IsEnabled") rule.condition = Condition::Enabled;
                    else if (p=="IsChecked") rule.condition = Condition::Checked;
                    else { Fail(trigger,"Unknown trigger"); return; }
                    rule.when = Flag(trigger->Find("Value"));
                    trigger.Each([&](VansUIRef setter) {
                        rule.property = setter->Find("Property");
                        auto value = Resolve(setter,setter->Find("Value"));
                        if (rule.property=="Opacity") rule.opacity = Number(value,1);
                        else if ((rule.property!="Background" && rule.property!="BorderBrush" &&
                                  rule.property!="Foreground") || !Color(value,rule.color))
                            Fail(setter,"Unsupported trigger setter "+rule.property);
                        n.triggers.push_back(rule);
                    });
                });
            }

            void Properties(VansUIRef r, VansUIIndex i)
            {
                auto& n = tree.nodes[i];
                VansUIRef style;
                std::string_view key;
                if (Extension(r->Find("Style"),"{StaticResource ",key))
                {
                    style = Lookup(std::string(key));
                    if (!style || style->kind!=Kind::Style || style->Find("TargetType")!=VansUIBlueprint::Tag(n.kind))
                        Fail(r,"Missing or incompatible style "+std::string(key));
                }
                else style = Lookup("@"+std::string(VansUIBlueprint::Tag(n.kind)));
                VansUIRef t = r.Child(Kind::ButtonTemplate).Child(Kind::ControlTemplate);
                bool boundText = false;
                auto get = [&](std::string_view property) -> std::string_view {
                    auto v = r->Find(property);
                    if (v.empty() && style)
                        style.Each([&](VansUIRef s) {
                            if (s->Find("Property")==property) v=s->Find("Value");
                        });
                    std::string_view arg;
                    if (Extension(v,"{fe:Bind ",arg))
                    {
                        tree.bindings.emplace(arg,std::make_pair(i,std::string(property)));
                        if (property=="Text" || property=="Content") boundText = true;
                        return {};
                    }
                    return Resolve(r,v);
                };
                if (!t && style)
                    style.Each([&](VansUIRef s) {
                        if (s->Find("Property")=="Template") t=s.Child(Kind::SetterValue).Child(Kind::ControlTemplate);
                    });
                n.name = r->Find("Name");
                if (!n.name.empty()) tree.names.emplace(n.name,i);
                n.hit = Flag(get("IsHitTestVisible"),true);
                n.enabled = Flag(get("IsEnabled"),true);
                n.clip = Flag(get("ClipToBounds")) || n.kind==Kind::ScrollViewer;
                n.focusable = Flag(get("Focusable"),n.Button() || n.kind==Kind::TextBox ||
                    n.kind==Kind::PasswordBox || n.kind==Kind::Slider);
                n.checked = Flag(get("IsChecked"));
                n.tab = int(Number(get("TabIndex")));
                n.horizontal = Align(get("HorizontalAlignment"));
                n.vertical = Align(get("VerticalAlignment"));
                n.width = Number(get("Width"),kUIAuto);
                n.height = Number(get("Height"),kUIAuto);
                n.minWidth = Number(get("MinWidth"));
                n.minHeight = Number(get("MinHeight"));
                n.maxWidth = std::max(n.minWidth,Number(get("MaxWidth"),kUIUnlimited));
                n.maxHeight = std::max(n.minHeight,Number(get("MaxHeight"),kUIUnlimited));
                n.left = Number(get("Canvas.Left"),kUIAuto);
                n.top = Number(get("Canvas.Top"),kUIAuto);
                n.margin = Edges(get("Margin"));
                n.padding = Edges(get("Padding"));
                n.corners = Edges(get("CornerRadius"));
                n.border = Edges(get("BorderThickness"));
                n.row = int(Number(get("Grid.Row")));
                n.column = int(Number(get("Grid.Column")));
                n.across = get("Orientation")=="Horizontal";
                n.origin = Pair(get("RenderTransformOrigin"));
                auto stretch = get("Stretch");
                if (stretch=="Fill") n.stretch = VansUIStretch::Fill;
                if (stretch=="UniformToFill") n.stretch = VansUIStretch::UniformToFill;
                if (stretch=="None") n.stretch = VansUIStretch::None;
                if (get("Visibility")=="Hidden") n.visibility = VansUIVisibility::Hidden;
                if (get("Visibility")=="Collapsed") n.visibility = VansUIVisibility::Collapsed;
                if (n.parent!=kNoUI)
                {
                    auto& parent = tree.nodes[n.parent];
                    n.font = parent.font;
                    n.brushes.foreground = parent.brushes.foreground;
                }
                if (n.Button() && !t)
                {
                    n.brushes.background = 0xffe1e1e1;
                    n.brushes.border = 0xff707070;
                    if (get("BorderThickness").empty()) n.border = {1,1,1,1};
                    if (get("Padding").empty()) n.padding = {4,2,4,2};
                }
                auto color = [&](std::string_view prop, std::uint32_t& out) {
                    auto v = get(prop);
                    if (!v.empty() && !Color(v,out)) Fail(r,"Invalid color for "+std::string(prop));
                };
                color("Foreground",n.brushes.foreground);
                color("Background",n.brushes.background);
                color("Fill",n.brushes.background);
                color("BorderBrush",n.brushes.border);
                color("Stroke",n.stroke);
                n.thickness = Number(get("StrokeThickness"),1);
                n.brushes.opacity = std::clamp(Number(get("Opacity"),1),0.f,1.f);
                if (!get("FontFamily").empty()) n.font.family = get("FontFamily");
                n.font.size = Number(get("FontSize"),n.font.size);
                n.font.lineHeight = Number(get("LineHeight"));
                n.font.wrap = get("TextWrapping")=="Wrap";
                n.font.alignment = get("TextAlignment")=="Center" ? .5f : get("TextAlignment")=="Right" ? 1.f : 0.f;
                if (!get("FontWeight").empty())
                    n.font.weight = get("FontWeight")=="Bold" ? 700 : get("FontWeight")=="SemiBold" ? 600 : 400;
                if (n.kind==Kind::TextBox || n.kind==Kind::PasswordBox)
                {
                    n.edit = std::make_unique<VansUIEdit>();
                    n.edit->maxLength = size_t(Number(get("MaxLength"),65535));
                    n.clip = true;
                }
                if (n.Text())
                {
                    n.text = get(n.Button() ? "Content" : "Text");
                    if (n.text.empty()) n.text = Trim(r->text);
                    if (!boundText && !n.name.empty()) tree.bindings.emplace(n.name,std::make_pair(i,"Text"));
                }
                if (n.Button())
                {
                    CommandKeys(n,get("Command"));
                    n.parameter = get("CommandParameter");
                    for (auto& command : n.commands) tree.bindings.emplace(command,std::make_pair(i,""));
                    if (t) Template(t,n);
                }
                if (n.kind==Kind::Slider || n.kind==Kind::ProgressBar)
                {
                    n.minimum = Number(get("Minimum"));
                    n.maximum = Number(get("Maximum"),100);
                    if (n.minimum>=n.maximum) Fail(r,"Invalid range");
                    else n.value = std::clamp(Number(get("Value")),n.minimum,n.maximum);
                }
                if (n.kind==Kind::Image)
                {
                    auto source = get("Source");
                    if (env.image) n.texture = env.image(std::string(source));
                    if (!n.texture || !n.texture->Valid()) Fail(r,"Missing image "+std::string(source));
                }
                if (n.kind==Kind::Path) n.path = get("Data");
            }

            void Metadata(VansUIRef r, VansUINode& n)
            {
                auto tracks = [](VansUIRef defs, std::vector<VansUITrack>& out, const char* name) {
                    defs.Each([&](VansUIRef item) {
                        auto value = item->Find(name);
                        auto& track = out.emplace_back();
                        if (value.empty()) track.weight = 1;
                        else if (value.back()=='*') track.weight = Number(value.substr(0,value.size()-1),1);
                        else track.size = Number(value,kUIAuto);
                    });
                };
                tracks(r.Child(Kind::GridColumnDefinitions),n.columns,"Width");
                tracks(r.Child(Kind::GridRowDefinitions),n.rows,"Height");
                if (auto clip=r.Child(Kind::GridClip).Child(Kind::EllipseGeometry))
                {
                    n.ellipseClip = true;
                    auto c = Pair(clip->Find("Center"));
                    float x=Number(clip->Find("RadiusX")), y=Number(clip->Find("RadiusY"));
                    n.ellipse = {c.x-x,c.y-y,x*2,y*2};
                }
                auto transform = r.Child(n.kind==Kind::Canvas ? Kind::CanvasRenderTransform : Kind::GridRenderTransform);
                transform.Each([&](VansUIRef tr) {
                    n.center = {Number(tr->Find("CenterX")),Number(tr->Find("CenterY"))};
                    n.angle = Number(tr->Find("Angle"));
                    n.sx = Number(tr->Find("ScaleX"),1);
                    n.sy = Number(tr->Find("ScaleY"),1);
                });
                auto fill = r.Child(n.kind==Kind::Path ? Kind::PathFill : Kind::RectangleFill);
                if (auto gradient = fill.Child(Kind::LinearGradientBrush))
                {
                    n.gradient = std::make_unique<VansUIGradient>();
                    auto& g = *n.gradient;
                    g.absolute = gradient->Find("MappingMode")=="Absolute";
                    g.start = Pair(gradient->Find("StartPoint"));
                    g.end = Pair(gradient->Find("EndPoint"));
                    gradient.Each([&](VansUIRef stop) {
                        std::uint32_t color;
                        if (!Color(Resolve(stop,stop->Find("Color")),color)) Fail(stop,"Invalid gradient stop");
                        else g.stops.emplace_back(Number(stop->Find("Offset")),color);
                    });
                    std::stable_sort(g.stops.begin(),g.stops.end(),[](auto a,auto b){return a.first<b.first;});
                    if (g.stops.size()<2) Fail(gradient,"Missing gradient stops");
                }
                if (n.kind==Kind::Path && error.empty())
                {
                    std::string reason;
                    if (!BuildVansUIPath(n,reason)) Fail(r,reason);
                }
            }
            void Visit(VansUIRef r, VansUIIndex parent)
            {
                if (!error.empty()) return;
                if (r->kind>=Kind::ResourceDictionary || r->kind==Kind::ContentPresenter)
                {
                    Fail(r,"Expected visual element");
                    return;
                }
                auto resources = r.Child(Kind::GridResources);
                if (resources) Push(resources);
                auto i = static_cast<VansUIIndex>(tree.nodes.size());
                auto& n = tree.nodes.emplace_back();
                n.parent = parent;
                n.kind = r->kind;
                Properties(r,i);
                Metadata(r,n);
                if (n.focusable) tree.navigation.push_back(i);
                r.Each([&](VansUIRef child) {
                    if (child->kind>=Kind::ResourceDictionary) return;
                    if (n.Button()) n.visualContent = true;
                    Visit(child,i);
                });
                n.end = static_cast<VansUIIndex>(tree.nodes.size());
                if (resources) scopes.pop_back();
            }
        };
    }

    bool VansUITree::Instantiate(const VansUIBlueprint& source, const VansUIEnvironment& env, std::string& error)
    {
        if (source.nodes.empty() || source.nodes[0].end!=source.nodes.size())
        {
            error = "Unlinked UI blueprint";
            return false;
        }
        text = env.text;
        nodes.reserve(source.nodes.size());
        VansUIBuilder builder{*this,env,error};
        if (env.theme && !env.theme->nodes.empty()) builder.Push({env.theme.get(),0});
        builder.Visit({&source,0},kNoUI);
        std::stable_sort(navigation.begin(),navigation.end(),[&](auto a,auto b){return nodes[a].tab<nodes[b].tab;});
        return error.empty();
    }

    VansUIBrushes VansUITree::Colors(VansUIIndex i) const
    {
        const auto& n = nodes[i];
        auto colors = n.brushes;
        if (n.Button() && n.triggers.empty())
        {
            if (i==hover) colors.background = 0xffbee6fd;
            if (i==pressed) colors.background = 0xff84c6e9;
            if (i==focus || n.checked) colors.border = 0xff0078d7;
            if (!n.Enabled()) colors.opacity *= .5f;
        }
        for (auto& trigger : n.triggers)
        {
            using Condition = VansUITrigger::VansUICondition;
            bool state = false;
            switch (trigger.condition)
            {
            case Condition::Enabled: state=n.Enabled(); break;
            case Condition::Hover: state=i==hover; break;
            case Condition::Focus: state=i==focus; break;
            case Condition::Pressed: state=i==pressed; break;
            case Condition::Checked: state=n.checked; break;
            }
            if (state!=trigger.when) continue;
            if (trigger.property=="Background") colors.background = trigger.color;
            else if (trigger.property=="BorderBrush") colors.border = trigger.color;
            else if (trigger.property=="Foreground") colors.foreground = trigger.color;
            else colors.opacity = trigger.opacity;
        }
        return colors;
    }
}
