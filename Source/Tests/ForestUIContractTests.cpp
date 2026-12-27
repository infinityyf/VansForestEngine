#include "../EngineCore/UICompiler/VansUICompiler.h"
#include "../EngineCore/RuntimeUI/Format/VansUIAsset.h"
#include "../EngineCore/RuntimeUI/Core/VansUIRetainedDocument.h"
#include "../EngineCore/RuntimeUI/Public/VansUIViewModel.h"
#include "../EngineCore/RuntimeUI/Public/VansUIViewport.h"
#include "../EngineCore/RuntimeUI/Platform/VansUIWic.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

namespace
{
    using namespace VansRuntime;

#if defined(_MSC_VER) && defined(_DEBUG)
    // 独立测试进程只统计主线程热更新区间，保留调试器原有的检查钩子。
    thread_local unsigned* activeCounter=nullptr;
    _CRT_ALLOC_HOOK previousHook=nullptr;
    int __cdecl CountUIAllocation(int action,void* ptr,size_t bytes,int block,long request,
                                   const unsigned char* file,int line)
    {
        if (activeCounter && (action==_HOOK_ALLOC || action==_HOOK_REALLOC)) ++*activeCounter;
        return previousHook ? previousHook(action,ptr,bytes,block,request,file,line) : 1;
    }
#endif

    void Require(bool ok, const std::string& message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    VansUIBlueprint RoundTrip(std::string_view source)
    {
        VansUIBlueprint blueprint, loaded;
        std::string bytes, error, reencoded;
        if (!VansUICompiler::Compile(source, blueprint, error)) throw std::runtime_error(error);
        if (!blueprint.Encode(bytes, error)) throw std::runtime_error(error);
        if (!VansUIBlueprint::Decode(bytes, loaded, error)) throw std::runtime_error(error);
        Require(loaded.Encode(reencoded, error) && reencoded == bytes, "Non-deterministic UI binary");
        auto count = loaded.nodes.size();
        bytes[bytes.size()/2] ^= 1;
        Require(!VansUIBlueprint::Decode(bytes, loaded, error) && loaded.nodes.size() == count, "Corrupt UI accepted");
        for (size_t length : {size_t(0), size_t(8), reencoded.size() - 1})
            Require(!VansUIBlueprint::Decode(std::string_view(reencoded).substr(0,length), loaded, error),
                    "Truncated UI accepted");
        return loaded;
    }

    void CompilerContract()
    {
        const std::string head = R"(<Grid xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">)";
        auto valid = RoundTrip(head + R"(<TextBlock x:Name="Greeting" Text="早安 &amp; Good morning"/><Image Source="icons/a.png"/></Grid>)");
        Require(valid.nodes.size() == 3 && valid.nodes[0].end == 3 && valid.nodes[1].parent == 0 &&
                valid.nodes[1].Find("Text") == "早安 & Good morning" && valid.images.size() == 1, "UI attributes lost");
        std::string error;
        VansUIXamlAsset sourceAsset, restored;
        sourceAsset.blueprint = valid;
        std::string cooked;
        Require(!sourceAsset.Encode(cooked,error) && !error.empty(), "Cooked a missing image");
        sourceAsset.images.emplace("icons/a.png",std::make_shared<std::vector<uint8_t>>(4,255));
        Require(sourceAsset.Encode(cooked,error) && VansUIXamlAsset::Decode(cooked,restored,error) &&
            restored.images.at("icons/a.png")->size()==4, "UI archive lost image");
        for (size_t length=0;length<cooked.size();++length)
            Require(!VansUIXamlAsset::Decode(std::string_view(cooked).substr(0,length),restored,error),
                "Truncated archive accepted");
        cooked[cooked.size()-9]^=1;
        Require(!VansUIXamlAsset::Decode(cooked,restored,error) && !error.empty() &&
            restored.images.size()==1 && !VansUIXamlAsset::Decode(head+"</Grid>",restored,error),
            "Corrupt archive accepted or raw markup loaded");
        auto reject = [&](const std::string& source)
        {
            Require(!VansUICompiler::Compile(source, valid, error) && !error.empty() &&
                valid.nodes.size() == 3 && valid.nodes[1].Find("Name") == "Greeting", "Invalid UI published " + source.substr(0,200));
        };
        for (const char* invalid : {R"(<Grid Width="-1"/>)",R"(<Button Unsupported="x"/>)",R"(<Grid Width="nan"/>)",
            R"(<Shape/>)",R"(<TextBlock Text="{Run script}"/>)",R"(<Grid Name="x"/><Border x:Name="x"/>)",
            R"(<Grid xmlns="urn:other"/>)", R"(<Grid>)",
            R"(<TextBlock><Button/></TextBlock>)", R"(<Grid.Clip><Rectangle/></Grid.Clip>)",
            R"(<Grid Background="{fe:Bind Color}"/>)", R"(<Grid Width="{fe:Bind }"/>)"})
            reject(head + invalid + "</Grid>");
        reject("<!DOCTYPE Grid [<!ENTITY hidden 'foo'>]>" + head + "&hidden;</Grid>");
        std::string deep = head;
        for (int i=0;i<129;++i) deep += "<Grid>";
        for (int i=0;i<130;++i) deep += "</Grid>";
        reject(deep);
    }

    using Type=VansUIInputType;
    using Key=VansUIKey;
    using Document=VansUIRetainedDocument;
    std::string Read(const std::filesystem::path& path)
    {
        std::ifstream file(path,std::ios::binary);
        Require(file.good(),"Cannot open "+path.u8string());
        return {std::istreambuf_iterator<char>(file),{}};
    }

    auto Create(const VansUIBlueprint& bp,const VansUIEnvironment& env)
    {
        std::string error;
        auto doc=Document::Create(bp,"test",env,error);
        Require(doc!=nullptr,error);
        doc->Show();
        doc->Update(0);
        return doc;
    }

    void CheckFrame(const VansUIFramePtr& frame)
    {
        Require(frame && frame->width && frame->height,"No frame");
        size_t first=0;
        for (const auto& range:frame->ranges)
        {
            Require(range.first==first && range.count>0 && range.count%3==0,"Draw range");
            if (range.texture) Require(range.texture->Valid(),"Texture");
            first+=range.count;
        }
        Require(first==frame->vertices.size(),"Missing vertices");
        for (auto& v:frame->vertices)
            Require(std::isfinite(v.x) && std::isfinite(v.y) && v.u>=-.001f && v.u<1.001f &&
                    v.v>=-.001f && v.v<1.001f,"Invalid vertex");
    }

    void StartButton(Document& doc)
    {
        VansUIRect box;
        auto button=doc.FindElement("BtnStartGame");
        auto actions=doc.FindElement("StartActions");
        auto settings=doc.FindElement("DisplayPanel");
        Require(button.IsValid() && button.GetText()=="开始游戏" && actions.IsValid() &&
                !actions.IsVisible() && settings.IsValid() && !settings.IsVisible(),"Start screen defaults");
        doc.SetSize(1920,1080);
        doc.Update(0);
        int clicks=0;
        button.BindClick([&]{++clicks;});
        auto click=[&](float x) {
            doc.Dispatch({Type::Move,{x,784}});
            doc.Dispatch({Type::Down,{x,784}});
            doc.Dispatch({Type::Up,{x,784}});
        };
        click(309);
        Require(!clicks,"Collapsed click");
        doc.FindElement("Black").SetVisible(false);
        actions.SetVisible(true);
        doc.Update(1);
        Require(doc.Bounds("BtnStartGame",box) && box.x==164 && box.y==748 && box.w==256 && box.h==72,
                "StartGame layout");
        auto original=doc.Frame();
        Require(std::any_of(original->ranges.begin(),original->ranges.end(),
            [](const auto& range) { return range.texture && range.count>0; }),"StartGame glyphs missing");
        click(600);
        Require(!clicks,"Outside click");
        doc.Dispatch({Type::Move,{309,784}});
        doc.Update(2);
        Require(doc.Frame()!=original,"Hover trigger");
        auto color=[&](std::uint32_t rgba) {
            for (auto v:doc.Frame()->vertices) if (v.rgba==rgba) return true;
            return false;
        };
        Require(color(0xa1030912) && color(0xff75c5ff),"Menu hover contrast");
        doc.Dispatch({Type::Down,{309,784}});
        doc.Update(3);
        Require(doc.Captured() && color(0xff123455) && color(0xffffffff),"Pressed/focus trigger");
        doc.Dispatch({Type::Up,{600,784}});
        Require(!clicks && !doc.Captured(),"Release outside");
        click(309);
        Require(clicks==1 && doc.Focused(),"StartGame Click");
        doc.Dispatch({Type::KeyDown,{},Key::Space});
        doc.Dispatch({Type::KeyDown,{},Key::Space});
        doc.Dispatch({Type::KeyUp,{},Key::Space});
        Require(clicks==2,"Space repeat");
        doc.Dispatch({Type::Down,{309,784}});
        actions.SetVisible(false);
        doc.Dispatch({Type::Up,{309,784}});
        doc.Dispatch({Type::KeyDown,{},Key::Enter});
        Require(clicks==2 && !doc.Focused() && !doc.Captured(),"Hidden control accepted input");
        settings.SetVisible(true);
        for(auto size : {std::pair{1280,720},{1920,1080},{3840,2160},{2520,1080},{1024,768}})
        {
            doc.SetSize(size.first,size.second);
            doc.Update(4);
            CheckFrame(doc.Frame());
            for(auto id: {"BtnBack","BtnApply","BtnLower","BtnHigher","BtnAuto","BtnSmall","BtnLarge","BtnFull"})
                Require(doc.Bounds(id,box) && box.w>0 && box.h>0 && box.x>=0 && box.y>=0 &&
                    box.x+box.w<=size.first && box.y+box.h<=size.second,"Display control outside frame");
        }
        std::cout<<"START_BUTTON_PASS clicks=0,0,1,2,2 bounds=164,748,256,72 display=5\n";
    }

    void ControlContract(const VansUIEnvironment& env)
    {
        auto doc=Create(RoundTrip(R"(<Canvas xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
            xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">
            <ToggleButton x:Name="Flag" Width="80" Height="40" Content="开关"/>
            <Slider x:Name="Range" Canvas.Left="100" Width="200" Height="40" Minimum="10" Maximum="110"/>
            <ProgressBar x:Name="Bar" Canvas.Top="60" Width="200" Height="20" Maximum="100"/>
            <ScrollViewer Canvas.Top="100" Width="100" Height="48">
                <StackPanel><Button Height="48" Content="第一行"/><Button x:Name="Next" Height="48" Content="第二行"/></StackPanel>
            </ScrollViewer>
            <PasswordBox x:Name="Secret" Canvas.Top="220" Width="280" Height="40"/>
        </Canvas>)"),env);
        auto click=[&](float x,float y) {
            doc->Dispatch({Type::Down,{x,y}});
            doc->Dispatch({Type::Up,{x,y}});
        };
        std::string value;
        click(40,20);
        auto flag=doc->FindElement("Flag");
        Require(flag.TryGetProperty("IsChecked",value) && value=="true","Toggle click");
        flag.SetProperty("IsEnabled","false");
        click(40,20);
        Require(flag.TryGetProperty("IsChecked",value) && value=="true","Disabled toggle changed");
        click(200,20);
        auto range=doc->FindElement("Range");
        Require(range.TryGetProperty("Value",value) && std::stof(value)==60,"Slider midpoint");
        doc->Dispatch({Type::KeyDown,{},Key::Right});
        Require(range.TryGetProperty("Value",value) && std::stof(value)==61,"Slider step");
        auto bar=doc->FindElement("Bar");
        Require(bar.SetProperty("Value","105") && bar.TryGetProperty("Value",value) && std::stof(value)==100,"Progress clamp");
        int hits=0;
        doc->FindElement("Next").BindClick([&]{++hits;});
        click(50,172);
        Require(!hits,"Hit through scroll clip");
        Require(doc->Dispatch({Type::Wheel,{50,124},Key::Unknown,-1}),"Wheel ignored");
        doc->Update(1);
        click(50,124);
        Require(hits==1,"Scrolled row missing");
        click(60,240);
        doc->Update(1.1);
        const auto emptyVertices=doc->Frame()->vertices.size();
        Require(doc->Dispatch({Type::Text,{},Key::Unknown,0,false,"输入测试"}),"Password input");
        doc->Update(1.2);
        Require(doc->Frame()->vertices.size()>emptyVertices,"Missing masked glyphs");
        doc->Dispatch({Type::KeyDown,{},Key::SelectAll});
        Require(!doc->FindElement("Secret").TryGetProperty("Text",value) && doc->Selection().empty(),"Password disclosure");
        doc->Update(2);
        CheckFrame(doc->Frame());
        doc->Close();
    }

    void RuntimeContract(const VansUIEnvironment& env)
    {
        VansUIViewport viewport;
        viewport.SetOutputSize(1920,1080);
        viewport.SetSceneViewport(410,160,1556,874);
        double x,y,u,v;
        Require(viewport.TransformMouseToView(799,378.5,x,y) && x==480 && y==270 &&
                viewport.TransformViewToMouse(x,y,u,v) && u==799 && v==378.5,"Viewport round trip");
        viewport.SetSceneViewport(0,0,1024,768);
        viewport.SetOutputSize(1536,960);
        Require(viewport.TransformMouseToView(320,240,x,y) && x==480 && y==300 &&
                viewport.TransformViewToMouse(x,y,u,v) && u==320 && v==240,"Fractional client to output mapping");
        viewport.SetSceneViewport(410,160,0,0);
        Require(!viewport.TransformMouseToView(0,0,x,y),"Minimized viewport");
        auto bp=RoundTrip(R"(<Grid xmlns="urn:forest:ui:2">
            <Grid.RowDefinitions><RowDefinition Height="40"/><RowDefinition Height="*"/></Grid.RowDefinitions>
            <Button Name="BtnMenu" Width="200" Content="菜单"/>
            <TextBlock Name="Score" Grid.Row="1" Text="得分"/>
            <TextBox Name="Edit" Grid.Row="1" Width="300" Height="80" MaxLength="6"/>
            <Button Name="Visual" Visibility="Collapsed"><Grid/></Button>
            </Grid>)");
        auto doc=Create(bp,env);
        auto button=doc->FindElement("BtnMenu");
        auto edit=doc->FindElement("Edit");
        auto label=doc->FindElement("Score");
        std::string text;
        Require(!doc->FindElement("Visual").TryGetProperty("Content",text),"Visual content lost");
        Require(button.SetProperty("Opacity",".6") && !button.SetProperty("Opacity","NaN") &&
            !button.SetProperty("Width","-5") && !button.SetProperty("Visible","wrong"),"Bad edit");
        int commands=0;
        {
            VansUIViewModel vm;
            vm.SetInt("Score",42);
            vm.BindCommand("OpenMenuCommand",[&]{ ++commands; });
            doc->SetDataContext(&vm);
            Require(label.GetText()=="42","VM initial");
            doc->Dispatch({Type::KeyDown,{},Key::Tab});
            doc->Dispatch({Type::KeyDown,{},Key::Enter});
            doc->Dispatch({Type::KeyUp,{},Key::Enter});
            Require(commands==1,"Command matching");
            vm.SetCommandCanExecute("OpenMenuCommand",false);
            doc->Dispatch({Type::Down,{960,20}});
            doc->Dispatch({Type::Up,{960,20}});
            Require(commands==1,"Disabled command");
            vm.SetString("Score","中文");
            Require(label.GetText()=="中文","VM change");
        }
        doc->Update(2);
        doc->Dispatch({Type::Down,{960,560}});
        doc->Dispatch({Type::Up,{960,560}});
        doc->Dispatch({Type::Composition,{},Key::Unknown,0,false,"pinyin"});
        Require(edit.GetText().empty(),"Premature IME commit");
        doc->Dispatch({Type::Text,{},Key::Unknown,0,false,"你好🌲"});
        doc->Dispatch({Type::KeyDown,{},Key::Backspace});
        Require(edit.GetText()=="你好","UTF-8 backspace");
        doc->Dispatch({Type::KeyDown,{},Key::Undo});
        Require(edit.GetText()=="你好🌲","Undo");
        doc->Update(3);
        auto snapshot=doc->Frame();
        const auto before=doc->Stats();
#if defined(_MSC_VER) && defined(_DEBUG)
        unsigned count=0;
        previousHook=_CrtSetAllocHook(CountUIAllocation);
        activeCounter=&count;
#endif
        for (int i=0;i<10000;++i) doc->Update(i);
#if defined(_MSC_VER) && defined(_DEBUG)
        activeCounter=nullptr;
        _CrtSetAllocHook(previousHook);
        std::cout<<"UI_STATIC updates=10000 debug_crt_allocations="<<count<<'\n';
        Require(count==0,"Static UI core allocated");
#endif
        auto after=doc->Stats();
        Require(doc->Frame()==snapshot && before.measured==after.measured && before.frames==after.frames &&
            before.shaped==after.shaped && before.arranged==after.arranged,"Static frame rebuilt");
        button.SetProperty("Translate.X","4");
        doc->Update(4);
        Require(doc->Stats().measured==before.measured && doc->Stats().shaped==before.shaped,"Transform remeasured");
        button.BindClick([&]{doc->Close();});
        button.BindClick([&]{throw std::runtime_error("Callback after close");});
        doc->Dispatch({Type::Down,{960,20}});
        doc->Dispatch({Type::Up,{960,20}});
        Require(!button.IsValid() && !edit.IsValid() && !label.SetProperty("Text","orphan"),"Stale handle");
        CheckFrame(snapshot);
        std::cout<<"RETAINED_UI_PASS static_frames=10000 viewport=1 vm=1 ime_model=1 stale_handles=1\n";
    }
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        CompilerContract();
        VansUIEnvironment env;
        env.text=CreateVansUITextService();
        Require(!!env.text,"Cannot initialize text service");
        RuntimeContract(env);
        ControlContract(env);
        for (int i=1;i<argc;++i)
            if (std::filesystem::path(argv[i]).filename()=="BaseTheme.xaml")
                env.theme=std::make_shared<VansUIBlueprint>(RoundTrip(Read(argv[i])));
        size_t nodes = 0;
        for (int i = 1; i < argc; ++i)
        {
            const std::filesystem::path path(argv[i]);
            std::cout << path.u8string() << std::endl;
            auto bp=RoundTrip(Read(path));
            nodes+=bp.nodes.size();
            if (bp.nodes.front().kind==VansUIKind::ResourceDictionary) continue;
            auto root=path.parent_path();
            while (!root.empty() && root.filename()!="Assets" && root.parent_path()!=root) root=root.parent_path();
            root=root.parent_path();
            auto local=env;
            if (std::filesystem::is_directory(root/"Assets/UI/Fonts"))
            {
                std::vector<std::shared_ptr<const std::vector<std::uint8_t>>> fonts;
                for (auto& item:std::filesystem::directory_iterator(root/"Assets/UI/Fonts"))
                {
                    auto ext=item.path().extension();
                    if (ext!=".ttf" && ext!=".otf") continue;
                    auto bytes=Read(item.path());
                    fonts.push_back(std::make_shared<std::vector<std::uint8_t>>(bytes.begin(),bytes.end()));
                }
                local.text=CreateVansUITextService(fonts);
                Require(!!local.text,"Font collection");
            }
            local.image=[&](const std::string& name) {
                auto image=std::filesystem::u8path(name);
                auto bytes=Read((image.has_root_directory()?root:path.parent_path())/image.relative_path());
                return DecodeVansUIImage(bytes.data(),bytes.size());
            };
            auto doc=Create(bp,local);
            for (auto& record:bp.nodes)
                if (!record.Find("Name").empty())
                    Require(doc->FindElement(std::string(record.Find("Name"))).IsValid(),"Missing element");
            for (auto extent:{std::pair{1280,720},{1920,1080},{2560,1440},{3840,2160},{2520,1080},{1024,768}})
            {
                doc->SetSize(extent.first,extent.second);
                doc->Update(0);
                CheckFrame(doc->Frame());
            }
            if (doc->FindElement("BtnStartGame").GetText()=="开始游戏" && path.parent_path().parent_path().parent_path().filename()=="LightGoesOnSliceDemoProject")
                StartButton(*doc);
        }
        std::cout << "ForestUI compiler PASS documents=" << argc-1 << " nodes=" << nodes << '\n';
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
