#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeUI/Core/VansUIRetainedDocument.h"
#include "../EngineCore/RuntimeUI/Public/VansUIViewModel.h"
#include "../EngineCore/RuntimeUI/Format/VansUIAsset.h"
#include "../EngineCore/UICompiler/VansUICompiler.h"
#include "../EngineCore/RuntimeUI/Platform/VansUIWic.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <filesystem>

namespace
{
    using namespace VansRuntime;
    using namespace VansGraphics;
    namespace fs=std::filesystem;
    using Clock=std::chrono::steady_clock;
    constexpr uint32_t width=1920,height=1080;
    void RequireUI(bool ok,const std::string& message)
    {
        if (!ok) throw std::runtime_error(message);
    }
    struct VansUIWindow final : INativeWindowProvider
    {
        GLFWwindow* window=nullptr;
        void* GetNativeWindowHandle() const override { return window; }
        ~VansUIWindow() { if (window) glfwDestroyWindow(window); glfwTerminate(); }
    };
    uint32_t errors=0;
    VKAPI_ATTR VkBool32 VKAPI_CALL ValidateUI(VkDebugUtilsMessageSeverityFlagBitsEXT,
        VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* data,void*)
    {
        ++errors;
        std::cerr<<"UI validation: "<<data->pMessage<<'\n';
        return VK_FALSE;
    }
    struct VansUIFixture
    {
        VansVKDevice& device;
        VkDevice vk;
        VkRenderPass pass=VK_NULL_HANDLE;
        VkFramebuffer target=VK_NULL_HANDLE;
        VkQueryPool queries=VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT messenger=VK_NULL_HANDLE;
        PFN_vkDestroyDebugUtilsMessengerEXT destroy=nullptr;
        VansVKCommandBuffer command;
        VansVKBuffer readback;
        VansVKImage color;
        VansVKUIRenderer renderer;
        VansVKUIStats stats;
        double recordMs=0;
        bool allocated=false,loaded=false;
        explicit VansUIFixture(VansVKDevice& d):device(d),vk(d.GetLogicDevice()) {}
        ~VansUIFixture()
        {
            device.WaitForIdle();
            renderer.ShutdownAtIdle();
            if (target) vkDestroyFramebuffer(vk,target,nullptr);
            if (pass) vkDestroyRenderPass(vk,pass,nullptr);
            if (queries) vkDestroyQueryPool(vk,queries,nullptr);
            if (readback.GetNativeBuffer()) readback.DestroyVulkanBuffer(vk);
            if (color.GetImage()) color.DestroyVulkanImage(vk);
            if (command.m_CommandBufferFinishSubmitFence)
                vkDestroyFence(vk,command.m_CommandBufferFinishSubmitFence,nullptr);
            if (allocated) command.DestroyVulkanCommandBuffer(vk);
            if (loaded) VansShaderManager::Get().ReleaseLoadedShaderAssets();
            if (messenger) destroy(device.GetInstance(),messenger,nullptr);
        }
        void Init(const fs::path& root,const fs::path& scratch)
        {
            auto create=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(device.GetInstance(),"vkCreateDebugUtilsMessengerEXT"));
            destroy=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(device.GetInstance(),"vkDestroyDebugUtilsMessengerEXT"));
            if (create && destroy)
            {
                VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
                info.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                info.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
                info.pfnUserCallback=ValidateUI;
                RequireUI(create(device.GetInstance(),&info,nullptr,&messenger)==VK_SUCCESS,"Validation messenger");
            }
            auto& shaders=VansShaderManager::Get();
            bool found=false;
            VisitBuiltInShaderPrograms(VansWindowsShaderTarget,VansBuiltInShaderSet::Startup,[&](VansShaderEntry&& entry) {
                if (entry.name!="ForestUI") return;
                shaders.RegisterShader(std::move(entry));
                found=true;
            });
            loaded=true;
            RequireUI(found && shaders.LoadAll(root.generic_string()+"/",scratch/"Shaders",vk),"ForestUI shader registration or compile");
            CommandBufferCreateParams params{VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
            allocated=command.CreateVulkanCommandBuffer(device,device.GetGraphicsQueueFamilyIndex(),params);
            RequireUI(allocated,"UI command buffer");
            VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            RequireUI(vkCreateFence(vk,&fence,nullptr,&command.m_CommandBufferFinishSubmitFence)==VK_SUCCESS,"UI fence");
            VkQueryPoolCreateInfo timestamps{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            timestamps.queryType=VK_QUERY_TYPE_TIMESTAMP;
            timestamps.queryCount=2;
            RequireUI(vkCreateQueryPool(vk,&timestamps,nullptr,&queries)==VK_SUCCESS,"UI timestamps");
            const VkFormat format=VK_FORMAT_R8G8B8A8_UNORM;
            RequireUI(color.CreateVulkanImage(vk,{width,height,1},format,1,1,VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_SAMPLE_COUNT_1_BIT),"UI output");
            RequireUI(readback.CreatVulkanBuffer(vk,width*height*4,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && readback.PersistentMap(),"UI readback");
            VkAttachmentDescription attachment{0,format,VK_SAMPLE_COUNT_1_BIT,VK_ATTACHMENT_LOAD_OP_CLEAR,
                VK_ATTACHMENT_STORE_OP_STORE,VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,
                VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
            VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription sub{};
            sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount=1; sub.pColorAttachments=&ref;
            VkSubpassDependency dep{0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,0};
            VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            rp.attachmentCount=rp.subpassCount=rp.dependencyCount=1;
            rp.pAttachments=&attachment; rp.pSubpasses=&sub; rp.pDependencies=&dep;
            RequireUI(vkCreateRenderPass(vk,&rp,nullptr,&pass)==VK_SUCCESS,"UI render pass");
            auto view=color.GetImageView();
            VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fb.renderPass=pass; fb.attachmentCount=1; fb.pAttachments=&view;
            fb.width=width; fb.height=height; fb.layers=1;
            RequireUI(vkCreateFramebuffer(vk,&fb,nullptr,&target)==VK_SUCCESS,"UI framebuffer");
        }

        double Run(const VansUIFrameList& frames,uint32_t slot,bool copy)
        {
            auto cmd=command.GetVKCommandBuffer();
            RequireUI(command.ResetCommandBuffer(false) && command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"UI begin");
            vkCmdResetQueryPool(cmd,queries,0,2);
            vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,queries,0);
            auto recordBegin=Clock::now();
            RequireUI(renderer.Prepare(vk,cmd,pass,slot,frames),"UI upload");
            VkClearValue clear{};
            VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            info.renderPass=pass; info.framebuffer=target; info.renderArea.extent={width,height};
            info.clearValueCount=1; info.pClearValues=&clear;
            vkCmdBeginRenderPass(cmd,&info,VK_SUBPASS_CONTENTS_INLINE);
            VkViewport viewport{0,0,float(width),float(height),0,1};
            vkCmdSetViewport(cmd,0,1,&viewport);
            vkCmdSetScissor(cmd,0,1,&info.renderArea);
            renderer.Draw(cmd);
            vkCmdEndRenderPass(cmd);
            recordMs=std::chrono::duration<double,std::milli>(Clock::now()-recordBegin).count();
            stats=renderer.Stats();
            vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,queries,1);
            if (copy)
            {
                VkBufferImageCopy region{};
                region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                region.imageExtent={width,height,1};
                vkCmdCopyImageToBuffer(cmd,color.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.GetNativeBuffer(),1,&region);
                VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
            }
            RequireUI(command.EndCommandBufferRecord(),"UI end");
            auto fence=command.m_CommandBufferFinishSubmitFence;
            RequireUI(vkResetFences(vk,1,&fence)==VK_SUCCESS,"UI fence reset");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount=1;
            submit.pCommandBuffers=&cmd;
            auto result=vkQueueSubmit(device.GetGraphicsQueue(),1,&submit,fence);
            renderer.Submitted(result==VK_SUCCESS);
            RequireUI(result==VK_SUCCESS && vkWaitForFences(vk,1,&fence,VK_TRUE,10000000000ULL)==VK_SUCCESS,"UI submit");
            if (copy) readback.InvalidateMappedRange(0,width*height*4);
            uint64_t ticks[2]{};
            RequireUI(vkGetQueryPoolResults(vk,queries,0,2,sizeof(ticks),ticks,8,VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT)==VK_SUCCESS,"UI query");
            return double(ticks[1]-ticks[0])*device.GetDeviceProperties().limits.timestampPeriod/1e6;
        }
    };

    auto Load(const fs::path& path)
    {
        std::ifstream input(path,std::ios::binary);
        std::string source{std::istreambuf_iterator<char>(input),{}};
        std::string bytes,error;
        VansUIXamlAsset asset,loaded;
        if (!VansUIXamlAsset::Import(path,source,asset,error) || !asset.Encode(bytes,error) ||
            !VansUIXamlAsset::Decode(bytes,loaded,error)) throw std::runtime_error(error);
        VansUIEnvironment env;
        std::vector<VansUIXamlAsset::Bytes> fonts;
        for (auto& f:loaded.fonts) fonts.push_back(f.second);
        env.text=CreateVansUITextService(fonts);
        env.image=[&](const std::string& name) {
            auto& image=*loaded.images.at(name);
            return DecodeVansUIImage(image.data(),image.size());
        };
        auto doc=VansUIRetainedDocument::Create(loaded.blueprint,path.u8string(),env,error);
        RequireUI(env.text && doc,error);
        doc->SetSize(width,height);
        doc->Show();
        doc->Update(0);
        return doc;
    }

    // 压力负载使用固定节点池。列表数据索引属于夹具，界面仅保留可见行。
    auto StressUI(bool rows,std::vector<VansUIElementHandle>& controls)
    {
        std::string xml=R"(<Grid xmlns="urn:forest:ui:2" ClipToBounds="True">)";
        for (int i=1;i<8;++i) xml+=R"(<Grid ClipToBounds="True">)";
        xml+="<Canvas>";
        const int count=rows?40:1000;
        for (int i=0;i<count;++i)
        {
            xml+="<TextBlock Name=\"Item"+std::to_string(i)+"\" FontSize=\"16\" Text=\"星林\" Canvas.Left=\""+
                std::to_string(rows?100:i%40*48)+"\" Canvas.Top=\""+std::to_string(rows?i*26:i/40*42)+"\"/>";
        }
        if (rows) xml+=R"(<TextBox Name="Edit" Canvas.Left="600" Canvas.Top="80" Width="320" Height="40"/>)";
        xml+="</Canvas>";
        for (int i=0;i<8;++i) xml+="</Grid>";
        VansUIBlueprint bp;
        VansUIEnvironment env;
        env.text=CreateVansUITextService();
        std::string error;
        RequireUI(VansUICompiler::Compile(xml,bp,error),error);
        auto doc=VansUIRetainedDocument::Create(bp,"benchmark",env,error);
        RequireUI(!!doc,error);
        doc->SetSize(width,height);
        doc->Show();
        doc->Update(0);
        controls.clear();
        for (int i=0;i<count;++i)
            controls.push_back(doc->FindElement("Item"+std::to_string(i)));
        if (rows)
        {
            doc->Dispatch({VansUIInputType::Down,{610,90}});
            doc->Dispatch({VansUIInputType::Up,{610,90}});
            RequireUI(doc->Focused(),"Text input focus");
        }
        else RequireUI(doc->Frame()->vertices.size()>=12000,"Incomplete glyph stress frame");
        return doc;
    }

    double P95(std::vector<double>& samples)
    {
        std::sort(samples.begin(),samples.end());
        return samples[(samples.size()*95-1)/100];
    }
}

bool RunForestUIGpuContract(const char* sourcePath,const char* output)
{
    try
    {
        const auto root=fs::path(__FILE__).parent_path().parent_path().parent_path();
        const auto folder=fs::absolute(fs::u8path(output));
        fs::create_directories(folder);
        auto source=fs::absolute(fs::u8path(sourcePath));
        VANS_INIT_MAIN_THREAD();
        auto doc=Load(source);
        auto button=doc->FindElement("BtnStartGame");
        // 同名 XAML 和控件可属于不同项目，像素基线必须限定到项目内路径。
        const auto folderUI=source.parent_path();
        const auto project=folderUI.parent_path().parent_path().filename();
        const bool slice=project=="LightGoesOnSliceDemoProject" && folderUI.filename()=="UI";
        const bool start=slice && source.filename()=="StartGame.xaml";
        const bool hud=slice && source.filename()=="SliceHUD.xaml";
        const auto owner=folderUI.parent_path().parent_path().parent_path().filename();
        const bool hall=(owner=="DemoHallProject" || owner=="DemoHall2Project") &&
            folderUI.filename()=="Views" && source.filename()=="StartGame.xaml";
        if (start || hall) RequireUI(button.GetText()=="开始游戏","Start text");
        if (start) { button.SetVisible(true); doc->Update(1); }
        VansUIViewModel model;
        auto marker=doc->FindElement("GuideMarker");
        auto retry=doc->FindElement("RetryPanel");
        auto objective=doc->FindElement("ObjectivePanel");
        int attempts=0;
        if (hud)
        {
            doc->SetDataContext(&model);
            model.SetString("Objective","沿着街道向前走，穿过路口，寻找亮着灯的办公室");
            model.SetString("DetailText","跟随指引前进");
            model.SetString("Phase","生命 100");
            model.SetString("GuideDistance","24 m");
            doc->FindElement("BtnRetry").BindClick([&]{ ++attempts; });
            auto click=[&]{
                doc->Dispatch({VansUIInputType::Down,{960,535}});
                doc->Dispatch({VansUIInputType::Up,{960,535}});
            };
            retry.SetVisible(true);
            doc->Update(.2);
            click();
            RequireUI(attempts==1,"HUD retry missed");
            retry.SetVisible(false);
            for (auto name:{"HealthPanel","ObjectivePanel","DetailText","GuideMarker"})
                doc->FindElement(name).SetVisible(true);
            RequireUI(marker.SetProperty("Canvas.Left","688") && marker.SetProperty("Canvas.Top","270"),"HUD marker layout");
            doc->Update(1);
            click();
            RequireUI(attempts==1,"Collapsed retry received click");
        }
        VansUIWindow window;
        RequireUI(glfwInit()==GLFW_TRUE,"UI GLFW init");
        glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
        window.window=glfwCreateWindow(64,64,"ForestUI contract",nullptr,nullptr);
        RequireUI(!!window.window,"UI test window");
        auto device=std::make_unique<VansVKDevice>(VkExtent2D{64,64},&window);
        RequireUI(device->IsInitialized(),"UI Vulkan initialization");
        m_GraphicsDevice=device.get();
        {
            VansUIFixture fixture(*device);
            fixture.Init(root,folder);
            fixture.Run({},0,true);
            auto* pixels=static_cast<const uint8_t*>(fixture.readback.GetMappedPtr());
            RequireUI(pixels[3]==0,"Empty frame");
            auto snapshot=doc->Frame();
            fixture.Run({snapshot},0,true);
            if (hall)
            {
                VansUIRect box;
                RequireUI(button.IsVisible() && doc->Bounds("BtnStartGame",box) &&
                    box.w==240 && box.h==58 && box.x==840 && box.y>540 && box.y+box.h<height,"DemoHall button bounds");
                int ink=0;
                for (int y=static_cast<int>(box.y)+5;y<box.y+box.h-5;++y)
                for (int x=900;x<1020;++x)
                    if (std::abs(int(pixels[(y*width+x)*4])-int(pixels[(y*width+860)*4]))>80) ++ink;
                RequireUI(ink>100,"DemoHall button text");
            }
            if (hud)
            {
                auto ink=[&](int x,int y,int w,int h){
                    int n=0;
                    for (int r=y;r<y+h;++r)
                    for (int c=x;c<x+w;++c) if (pixels[(r*width+c)*4]>170) ++n;
                    return n;
                };
                RequireUI(ink(108,72,440,40)>300 && ink(108,114,440,40)>300 && ink(108,164,440,38)>200,"HUD wrapped text or detail missing");
                RequireUI(!ink(562,64,70,170) && ink(96,956,200,60)>150,"HUD overflow or health missing");
                RequireUI(ink(688,270,28,28)>60 && ink(652,302,100,40)>60,"HUD marker or distance missing");
            }
            if (source.filename()=="CS2HUD.xaml")
            {
                const auto* map=pixels+(149*width+125)*4;
                RequireUI(map[3]==255 && map[0]>20 && map[0]<130 && map[2]>map[0],"Radar hidden by ellipse stroke");
                RequireUI(pixels[(25*width+25)*4+3]==0,"Ellipse clip corner");
            }
            if (start)
            {
                auto pixel=[&](int x,int y){return pixels+(y*width+x)*4;};
                RequireUI(pixel(0,0)[3]==255 && pixel(0,0)[0]==0,"Background pixel");
                RequireUI(pixel(144,908)[0]>120 && pixel(143,908)[0]==0 && pixel(474,908)[0]==0,"Button edges");
                RequireUI(pixel(160,908)[0]>=28 && pixel(160,908)[0]<=32,"Button blend");
                int ink=0;
                for (int y=880;y<940;++y) for (int x=200;x<420;++x) if (pixel(x,y)[0]>180) ++ink;
                RequireUI(ink>400,"Missing Chinese glyphs");
            }
            std::ofstream file(folder/(source.stem().string()+".rgba"),std::ios::binary);
            file.write(reinterpret_cast<const char*>(pixels),size_t(width)*height*4);
            RequireUI(file.good(),"UI output file");
            std::vector<VansUIElementHandle> controls;
            for (int mode=0;mode<(start?4:hud?2:1);++mode)
            for (int round=0; round<5; ++round)
            {
                if (mode>=2 && !round) doc=StressUI(mode==3,controls);
                std::vector<double> cpu,gpu,record;
                uint64_t peakWrite=0;
                uint32_t peakDraws=0;
                VansUIFrameList list{snapshot};
                for (int i=0;i<2100;++i)
                {
                    auto begin=Clock::now();
                    if (mode==3)
                    {
                        const int first=(round*2100+i)%9961;
                        for (int row=0;row<40;++row)
                            controls[row].SetText("林间第 "+std::to_string(first+row+1)+" 行");
                        doc->Dispatch({VansUIInputType::KeyDown,{},VansUIKey::SelectAll});
                        doc->Dispatch({VansUIInputType::Text,{},VansUIKey::Unknown,0,false,i%2?"灯火":"如常"});
                    }
                    else if (mode==2)
                    {
                        for (int j=0;j<20;++j) controls[j].SetProperty("TranslateX",std::to_string((i+j)%10));
                        for (int j=20;j<200;++j) controls[j].SetProperty("Opacity",i%2?".5":"1");
                    }
                    else if (mode==1 && hud)
                    {
                        marker.SetProperty("Canvas.Left",std::to_string(650+i%720));
                        marker.SetProperty("Canvas.Top",std::to_string(270+i%360));
                        if (i%12==0) model.SetString("GuideDistance",std::to_string(i/12%99+1)+" m");
                        if (i%90==0)
                        {
                            const bool failed=i%360==270;
                            retry.SetVisible(failed);
                            objective.SetVisible(!failed);
                            marker.SetVisible(!failed);
                        }
                    }
                    else if (mode==1)
                    {
                        button.SetProperty("TranslateX",std::to_string(i%80));
                        button.SetText("开始游戏 "+std::to_string(i));
                    }
                    doc->Update(2+i*.016);
                    list[0]=doc->Frame();
                    auto end=Clock::now();
                    auto elapsed=fixture.Run(list,i%2,false);
                    if (i>=300)
                    {
                        cpu.push_back(std::chrono::duration<double,std::milli>(end-begin).count());
                        gpu.push_back(elapsed);
                        record.push_back(fixture.recordMs);
                        peakWrite=std::max(peakWrite,fixture.stats.writtenBytes);
                        peakDraws=std::max(peakDraws,fixture.stats.draws);
                    }
                }
                RequireUI(mode || !peakWrite,"Static UI reuploaded");
                RequireUI(!hud || (peakDraws>0 && peakDraws<=24),"HUD draw budget");
                RequireUI(!start || (peakDraws>0 && peakDraws<=(mode<2?16:mode==2?100:80)),"UI draw budget");
                if (mode==3) RequireUI(doc->FindElement("Edit").GetText()=="灯火","Edit while scrolling");
                std::cout<<"UI_BENCH dynamic="<<mode<<" round="<<round<<" frames=1800 main_p95_ms="<<P95(cpu)
                         <<" rt_p95_ms="<<P95(record)<<" gpu_p95_ms="<<P95(gpu)
                         <<" main_p99_ms="<<cpu[1781]<<" rt_p99_ms="<<record[1781]<<" gpu_p99_ms="<<gpu[1781]
                         <<" vertices="<<list[0]->vertices.size()<<" draws_max="<<peakDraws<<" write_max="<<peakWrite
                         <<" atlas_bytes="<<fixture.stats.atlasBytes<<" buffer_bytes="<<fixture.stats.bufferBytes<<'\n';
            }
            fixture.Run({},0,false);
            fixture.Run({},1,false);
            RequireUI(!fixture.stats.pages && !fixture.stats.bufferBytes && !fixture.stats.draws,"UI slots not retired");
            std::cout<<"UI_GPU device="<<device->GetDeviceProperties().deviceName<<" validation_messenger="<<(fixture.messenger!=nullptr)<<'\n';
        }
        RequireUI(!errors,"UI Vulkan validation errors");
        std::cout<<"UI_GPU_PASS\n";
        return true;
    }
    catch (const std::exception& e) { std::cerr<<"UI_GPU_FAIL "<<e.what()<<'\n'; return false; }
}
