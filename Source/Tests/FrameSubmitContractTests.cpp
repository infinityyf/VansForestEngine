#include "FrameSubmitContractTests.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPass.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKCommandBuffer.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKGraphicsCheckpoints.h"
#include "../EngineCore/RenderCore/VulkanCore/VansTexture.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKBindlessTextureTable.h"
#include "../EngineCore/RenderCore/VegetationCore/VansGrassWorkset.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKCascadeShadowReuse.h"
#include "../EngineCore/RenderCore/ShadowCore/VansShadowCasterStability.h"
#include "../EngineCore/RenderCore/VansRenderFrame.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VulkanCore/VansShader.h"
#include "../EngineCore/RenderCore/GICore/VansSSGIHistory.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKFaultReport.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathFrameGeometry.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPassCatalog.h"
#include "../EngineCore/RenderCore/VulkanCore/VansGIFrameSubmission.h"
#include "../EngineCore/ProjectSystem/Serialization/VansProjectSettingsJsonCodec.h"
#include "../EngineCore/ProjectSystem/VansProjectSettings.h"

#include "../EngineCore/AssetCore/VansAssetGuid.h"
#include <filesystem>
#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <iostream>
#include <stdexcept>
#include <functional>
#include <memory>
#include <limits>
#include <type_traits>

namespace
{
// MSVC Debug reserves a distinct caller-frame slot for every by-value snapshot
// argument/packet result, even when their source owners live on the heap. Keep
// each real publication call in a small non-inlined frame instead of accumulating
// megabytes of anonymous temporaries in one fixture's function prologue.
__declspec(noinline) bool SetFixtureScene(VansGraphics::VansRenderFrameBuilder& builder,
    const VansGraphics::VansRenderSceneFrameSnapshot& scene)
{
    return builder.SetScene(scene);
}

__declspec(noinline) bool SetFixtureScene(VansGraphics::VansRenderFrameBuilder& builder,
    VansGraphics::VansRenderSceneFrameSnapshot&& scene)
{
    return builder.SetScene(std::move(scene));
}

__declspec(noinline) std::unique_ptr<VansGraphics::VansRenderFramePacket> FinalizeFixtureFrame(
    VansGraphics::VansRenderFrameBuilder& builder)
{
    auto frame=std::move(builder).Finalize();
    return frame ? std::make_unique<VansGraphics::VansRenderFramePacket>(std::move(*frame)) : nullptr;
}

template<class Fn> struct ScopedFaultEntry
{
    Fn& entry;
    Fn saved;
    ScopedFaultEntry(Fn& target, Fn mock) : entry(target), saved(std::exchange(target,mock)) {}
    ~ScopedFaultEntry() { entry=saved; }
};

bool TestFrameEndImageRetirement()
{
    using namespace VansGraphics;
    // Exercise the real recorder with CPU-only images. No Vulkan instance or device is created.
    struct Scope { VkPipelineStageFlags stages; VkAccessFlags access; VkImageLayout oldLayout, newLayout; };
    static std::vector<Scope> captured;
    ScopedFaultEntry<PFN_vkCmdPipelineBarrier> capture(VansGraphics::vkCmdPipelineBarrier,
        [](VkCommandBuffer, VkPipelineStageFlags src, VkPipelineStageFlags, VkDependencyFlags,
            uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*,
            uint32_t count, const VkImageMemoryBarrier* images)
        {
            for (uint32_t i = 0; i < count; ++i)
                captured.push_back({src,images[i].srcAccessMask,images[i].oldLayout,images[i].newLayout});
        });
    VansVKCommandBuffer command{};
    auto& passes = *VansRenderPassManager::GetInstance();
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto depthRead = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    constexpr auto readers = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    unsigned missing = 0;
    for (uint32_t slot : {0u,1u})
    {
        auto& depth = passes.GetDepth(slot);
        auto& motion = passes.GetMotionVector(slot);
        for (auto* image : {&passes.GetColor(), &passes.GetNormal(slot), &passes.GetTreeLocalVisibility(slot),
                 &passes.GetGbuffer0(slot), &passes.GetGbuffer1(slot), &passes.GetGbuffer2(slot), &depth, &motion})
        {
            if (image->HasResources()) return false;
            *image = VansVKImage{};
            image->SetTrackedImageLayout(image == &depth ? depthRead : sampled);
        }
    }
    for (uint32_t slot : {0u,1u})
    {
        const bool preserve = slot == 1;
        captured.clear();
        passes.RecordFrameBufferImageLayoutReset(command,slot,preserve);
        if (captured.size() != (preserve ? 6u : 8u)) return false;
        for (const auto& s : captured)
        {
            if ((s.oldLayout != sampled && s.oldLayout != depthRead) || s.newLayout != VK_IMAGE_LAYOUT_GENERAL)
                return false;
            if ((s.stages & readers) != readers || !(s.access & VK_ACCESS_SHADER_READ_BIT)) ++missing;
        }
        if (passes.GetColor().GetImageLayout() != VK_IMAGE_LAYOUT_GENERAL ||
            passes.GetNormal(slot).GetImageLayout() != VK_IMAGE_LAYOUT_GENERAL ||
            passes.GetDepth(slot).GetImageLayout() != (preserve ? depthRead : VK_IMAGE_LAYOUT_GENERAL) ||
            passes.GetMotionVector(slot).GetImageLayout() != (preserve ? sampled : VK_IMAGE_LAYOUT_GENERAL))
            return false;
    }
    std::cout << "FRAME_END_READERS slots=2 preserve=0,1 barriers=14 missing=" << missing << std::endl;
    return missing == 0;
}

bool TestGraphicsCheckpoints()
{
    using Checkpoints=VansGraphics::VansVKGraphicsCheckpoints;
    if (Checkpoints::Requested(nullptr,"1") || Checkpoints::Requested("1",nullptr) ||
        Checkpoints::Requested("1","0") || !Checkpoints::Requested("1","1")) return false;
    const auto device=reinterpret_cast<VkPhysicalDevice>(100);
    const auto queue=reinterpret_cast<VkQueue>(101);
    const auto primary=reinterpret_cast<VkCommandBuffer>(102);
    const auto transfer=reinterpret_cast<VkCommandBuffer>(103);
    const auto window=reinterpret_cast<VkSurfaceKHR>(104);
    static uint32_t calls,mode;
    static std::vector<const void*> tokens;
    calls=mode=0; tokens.clear();
    const PFN_vkGetPhysicalDeviceQueueFamilyProperties2 families=[](VkPhysicalDevice,uint32_t* n,VkQueueFamilyProperties2* p) {
        if (*n!=3 || p[0].pNext || p[2].pNext || p[1].sType!=VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2) return;
        auto* out=static_cast<VkQueueFamilyCheckpointPropertiesNV*>(p[1].pNext);
        if (out && out->sType==VK_STRUCTURE_TYPE_QUEUE_FAMILY_CHECKPOINT_PROPERTIES_NV)
            out->checkpointExecutionStageMask=VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT|VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    };
    const auto mask=Checkpoints::Stages(device,1,3,families);
    if (mask!=(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT|VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT) ||
        Checkpoints::Stages(device,3,3,families) || Checkpoints::Stages(device,1,3,nullptr)) return false;
    const PFN_vkCmdSetCheckpointNV mark=[](VkCommandBuffer,const void* token) { tokens.push_back(token); };
    const PFN_vkGetQueueCheckpointDataNV read=[](VkQueue q,uint32_t* n,VkCheckpointDataNV* data) {
        ++calls;
        if (q!=reinterpret_cast<VkQueue>(101)) { *n=0; return; }
        if (!data) { *n=mode==1 ? 0 : 2; return; }
        if (*n!=2 || data[0].sType!=VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV ||
            data[1].sType!=VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV || mode==2) { *n=1; return; }
        data[0].stage=VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        data[1].stage=VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        if (mode==3)
        {
            data[0].pCheckpointMarker=&mode;
            data[1].pCheckpointMarker=nullptr;
        }
        else
        {
            data[0].pCheckpointMarker=const_cast<void*>(tokens.at(2));
            data[1].pCheckpointMarker=const_cast<void*>(tokens.at(1));
        }
    };
    Checkpoints c;
    const auto prefix=[&](Checkpoints& target,uint64_t frame,uint32_t slot) {
        std::vector<uint32_t> ids;
        for (const auto* name:{"graphics.begin","hints.begin","gbuffer.begin","gbuffer.end","sky.end"})
            ids.push_back(target.Mark(primary,{frame,slot},name));
        return ids;
    };
    if (prefix(c,1,0)!=std::vector<uint32_t>(5,0) || !tokens.empty()) return false;
    c.Configure(1,0,mark,read);
    c.Configure(1,mask,nullptr,read);
    c.Configure(1,mask,mark,nullptr);
    c.Mark(primary,{1,0},"pt.end");
    if (c.Enabled() || !tokens.empty() || !c.Report(VK_ERROR_DEVICE_LOST,queue).empty() || calls) return false;
    c.Configure(1,mask,mark,read);
    c.Mark(primary,{1,0},"pt.end");
    c.Mark(transfer,{2,1},"window.end",window,2);
    c.Mark(primary,{3,0},"rr.begin");
    c.Mark(primary,{3,0},"rr.end");
    if (tokens.size()!=4 || tokens[0]==tokens[2] || !c.Report(VK_SUCCESS,queue).empty() ||
        !c.Report(VK_TIMEOUT,queue).empty() || calls) return false;
    const auto report=c.Report(VK_ERROR_DEVICE_LOST,queue);
    if (report.find("stage=1 lastMarker=rr.begin serial=3 slot=0 cmd=")==std::string::npos ||
        report.find("stage=8192 lastMarker=window.end serial=2 slot=1 cmd=")==std::string::npos ||
        report.find("windowSlot=2")==std::string::npos || report.find("rr.end")!=std::string::npos ||
        !c.Report(VK_ERROR_DEVICE_LOST,queue).empty() || calls!=2) return false;
    std::cout<<"CHECKPOINT_CPU_SYNTHETIC "<<report<<"\n";
    c.ResetAfterDestroy();
    tokens.clear();
    c.Configure(1,mask,mark,read);
    if (prefix(c,1,0).back()!=5 || prefix(c,2,1).back()!=10 || prefix(c,3,0).back()!=15 ||
        prefix(c,3,0).back()!=20 || tokens[10]==tokens[15] || tokens[2]==tokens[12]) return false;
    // Same native command and frame, different recordings. The queue chooses the tokens.
    tokens[2]=tokens[19];
    tokens[1]=tokens[12];
    const auto early=c.Report(VK_ERROR_DEVICE_LOST,queue);
    if (early.find("stage=1 lastMarker=sky.end serial=3 slot=0")==std::string::npos ||
        early.find("markerId=20")==std::string::npos ||
        early.find("stage=8192 lastMarker=gbuffer.begin serial=3 slot=0")==std::string::npos ||
        early.find("markerId=13")==std::string::npos) return false;
    for (mode=1;mode<=3;++mode)
    {
        c.ResetAfterDestroy();
        c.Configure(1,mask,mark,read);
        c.Mark(primary,{4,1},"pt.end");
        const auto unknown=c.Report(VK_ERROR_DEVICE_LOST,queue);
        if (unknown.find("progress=unknown")==std::string::npos || unknown.find("lastMarker=")!=std::string::npos) return false;
    }
    c.ResetAfterDestroy();
    tokens.clear();
    mode=0;
    c.Configure(1,mask,mark,read);
    for (uint64_t serial=1;serial<=4097;++serial)
        c.Mark(primary,{serial,static_cast<uint32_t>((serial-1)%2)},"pt.regir.end");
    const auto full=c.Report(VK_ERROR_DEVICE_LOST,queue);
    if (tokens.size()!=4096 || full.find("progress=unknown capacity-exhausted")==std::string::npos ||
        full.find("lastMarker=pt.regir.end serial=3 slot=0")==std::string::npos ||
        full.find("serial=4097")!=std::string::npos) return false;
    c.ResetAfterDestroy();
    return !c.Enabled();
}

bool TestVulkanFaultCapture(VkDevice device)
{
    using namespace VansGraphics;
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("ForestFault-" + Vans::VansAssetGuid::New().ToString());
    const auto name = (dir / "vendor.dat").string();
    const auto shortName = (dir / "short.dat").string();
    const auto read = [](const std::string& path) {
        std::ifstream file(path,std::ios::binary);
        return std::vector<char>(std::istreambuf_iterator<char>(file), {});
    };
    static std::vector<char> blob;
    static VkResult status;
    {
        VkDeviceFaultVendorBinaryHeaderVersionOneEXT header{};
        header.headerSize = sizeof(header);
        header.headerVersion = VK_DEVICE_FAULT_VENDOR_BINARY_HEADER_VERSION_ONE_EXT;
        blob.assign(4096, 42);
        std::memcpy(blob.data(), &header, sizeof(header));
    }
    if (!fs::create_directory(dir)) return false;
    const auto simulate = [](VkDevice, VkDeviceFaultCountsEXT* counts, VkDeviceFaultInfoEXT* info) -> VkResult {
        if (!info || !info->pVendorBinaryData || counts->vendorBinarySize < blob.size() ||
            counts->vendorBinarySize > (16u << 20)) return VK_ERROR_UNKNOWN;
        counts->addressInfoCount = 1;
        counts->vendorInfoCount = 0;
        info->pAddressInfos[0] = { VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT, 0x12340000ull, 4096 };
        counts->vendorBinarySize = blob.size();
        std::memcpy(info->pVendorBinaryData, blob.data(), blob.size());
        return status;
    };
    PFN_vkGetDeviceFaultInfoEXT query = simulate;
    const bool healthy = ReadVulkanFaultOnce(device,VK_SUCCESS,query,name.c_str()).empty() &&
        query && !fs::exists(name);
    status = VK_SUCCESS;
    const auto saved = ReadVulkanFaultOnce(device,VK_ERROR_DEVICE_LOST,query,name.c_str());
    const bool single = !query && ReadVulkanFaultOnce(device,VK_ERROR_DEVICE_LOST,query,name.c_str()).empty();
    blob.back() ^= 1;
    query = simulate;
    const auto collision = ReadVulkanFaultOnce(device,VK_ERROR_DEVICE_LOST,query,name.c_str());
    blob.back() ^= 1;
    const bool exact = read(name) == blob;
    fs::remove(name);
    status = VK_INCOMPLETE;
    query = simulate;
    const auto partial = ReadVulkanFaultOnce(device,VK_ERROR_DEVICE_LOST,query,name.c_str());
    const bool partialBytes = read(name) == blob;
    fs::remove(name);
    const auto* shortWrite = WriteVulkanFaultBinary(shortName.c_str(),blob.data(),blob.size(),
        [](const void* p, size_t size, size_t n, FILE* f) { return std::fwrite(p,size,n-1,f); });
    const bool rejectedShort = !std::strcmp(shortWrite,"write-failed") && fs::file_size(shortName)==blob.size()-1;
    fs::remove(shortName);
    query = [](VkDevice, VkDeviceFaultCountsEXT* counts, VkDeviceFaultInfoEXT*) -> VkResult {
        ++counts->vendorBinarySize;
        counts->addressInfoCount = counts->vendorInfoCount = 0;
        return VK_SUCCESS;
    };
    const auto invalid = ReadVulkanFaultOnce(device,VK_ERROR_DEVICE_LOST,query,name.c_str());
    const bool pass = healthy && single && exact && partialBytes && rejectedShort && !query && !fs::exists(name) &&
        saved.find("partial=0") != std::string::npos && saved.find("capture=saved") != std::string::npos &&
        partial.find("partial=1") != std::string::npos && partial.find("address=0x12340000 precision=4096") != std::string::npos &&
        partial.find("capture=saved") != std::string::npos && collision.find("capture=create-failed") != std::string::npos &&
        invalid.find("capture=invalid-size") != std::string::npos;
    fs::remove(dir);
    blob.clear();
    return pass;
}

bool TestPublishedTransformSlotFrameBoundary()
{
    using namespace VansGraphics;
    const auto check=[](bool accepted,const char* reason)
    {
        if(!accepted)std::cerr<<"TRANSFORM_FRAME_BOUNDARY_FAIL "<<reason<<'\n';
        return accepted;
    };
    const auto makeScene=[]
    {
        auto scene=std::make_unique<VansRenderSceneFrameSnapshot>();
        scene->sceneReady=true;scene->sceneEpoch=71;
        scene->light.prepared=true;scene->light.punctualShadowMapWidth=64;
        scene->punctualShadow.prepared=true;
        scene->gi.prepared=true;scene->postProcess.prepared=true;scene->materials.prepared=true;
        scene->materials.pbr.elementStride=sizeof(VansBasePBRParam);
        scene->materials.cloth.elementStride=sizeof(VansClothGPUParam);
        scene->materials.treeLeaf.elementStride=sizeof(VansTreeLeafParamsGPU);
        scene->materials.skin.elementStride=sizeof(VansSkinGPUParam);
        scene->materials.custom.elementStride=sizeof(VansCustomMaterialPayload);
        // 逻辑模型槽不等于代理索引或快照下标，也无需连续或升序。
        const std::uint32_t slots[]{41u,0u,100003u};
        for(std::uint32_t index=0;index<3;++index)
        {
            VansRenderTransformFrameData transform;
            transform.proxy={7u+index,3u};transform.transformSlot=slots[index];
            transform.modelMatrix[3][0]=float(index+1);
            scene->transforms.push_back(transform);
        }
        return scene;
    };
    const auto makeBuilder=[]
    {
        auto builder=std::make_unique<VansRenderFrameBuilder>(VansRenderFrameId{9},VansLogicFrameId{12},VansSurfaceEpoch{2});
        VansRenderViewSnapshot view;view.viewportWidth=64;view.viewportHeight=64;
        if(!builder->SetView(view)||!builder->SetTiming({}))throw std::runtime_error("Transform frame fixture initialization failed");
        return builder;
    };
    auto source=makeScene();auto builder=makeBuilder();
    if(!check(SetFixtureScene(*builder,*source),"Sparse unordered logical model slots were rejected"))return false;
    auto frozen=FinalizeFixtureFrame(*builder);
    source->transforms.Edit(0,[&](auto& row){row.transformSlot=99u;});source->transforms.Edit(0,[&](auto& row){row.modelMatrix[3][0]=99.0f;});
    if(!check(frozen && frozen->Scene().transforms[0].transformSlot==41u &&
        frozen->Scene().transforms[1].transformSlot==0u && frozen->Scene().transforms[2].transformSlot==100003u &&
        frozen->Scene().transforms[0].modelMatrix[3][0]==1.0f,
        "Main mutation changed the published logical slot or model"))return false;
    using Mutation=std::function<void(VansRenderSceneFrameSnapshot&)>;
    const std::vector<std::pair<const char*,Mutation>> invalid{
        {"invalid proxy",[](auto& s){s.transforms.Edit(0,[&](auto& row){row.proxy={};});}},
        {"invalid logical slot",[](auto& s){s.transforms.Edit(0,[&](auto& row){row.transformSlot=VANS_INVALID_RENDER_TRANSFORM_SLOT;});}},
        {"slot exceeds draw ABI",[](auto& s){s.transforms.Edit(0,[&](auto& row){row.transformSlot=static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)())+1u;});}},
        {"distinct proxies overwrite one slot",[](auto& s){s.transforms.Edit(1,[&](auto& row){row.transformSlot=s.transforms[0].transformSlot;});}},
        {"same proxy repeats one slot",[](auto& s){s.transforms.Set(1,s.transforms[0]);}},
        {"NaN model",[](auto& s){s.transforms.Edit(0,[&](auto& row){row.modelMatrix[1][2]=(std::numeric_limits<float>::quiet_NaN)();});}},
        {"positive infinity model",[](auto& s){s.transforms.Edit(0,[&](auto& row){row.modelMatrix[2][1]=(std::numeric_limits<float>::infinity)();});}},
        {"negative infinity model",[](auto& s){s.transforms.Edit(0,[&](auto& row){row.modelMatrix[3][0]=-(std::numeric_limits<float>::infinity)();});}}
    };
    for(const auto& entry:invalid)
    {
        auto malformed=makeScene();auto warm=makeBuilder();
        if(!check(SetFixtureScene(*warm,*malformed),"Warm transform publication failed"))return false;
        entry.second(*malformed);auto admission=makeBuilder();
        if(!check(!SetFixtureScene(*admission,std::move(*malformed)),entry.first))return false;
        // 失败不得提交部分值，同一 builder 随后仍可发布完整合法帧。
        auto valid=makeScene();
        if(!check(SetFixtureScene(*admission,std::move(*valid)) && bool(FinalizeFixtureFrame(*admission)),
            "Rejected transform input partially committed publication"))return false;
    }
    // 修改页不会触及其余页；lambda 失败也不发布半个局部值。
    VansRenderPublishedArray<VansRenderTransformFrameData> pages;
    static_assert(std::is_same_v<decltype(pages[0]),const VansRenderTransformFrameData&>);
    static_assert(std::is_void_v<decltype(pages.emplace_back())>);
    for(std::uint32_t index=0;index<130;++index)
    {
        VansRenderTransformFrameData row;row.proxy={index+1u,7u};row.transformSlot=index;
        pages.push_back(row);
    }
    auto previous=pages;
    pages.Edit(65,[](auto& row){row.modelMatrix[3][0]=9.0f;});
    std::size_t changed=0;
    pages.ForEachChangedPage(previous,[&](std::size_t first,const auto* rows,std::size_t count){
        if(first==64 && count==64 && rows[1].modelMatrix[3][0]==9.0f)++changed;
    });
    if(!check(changed==1 && pages.PageIdentity(0)==previous.PageIdentity(0) &&
        pages.PageIdentity(65)!=previous.PageIdentity(65) && previous[65].modelMatrix[3][0]==0.0f,
        "COW edit did not preserve the frozen unmodified pages"))return false;
    const auto pageBeforeThrow=pages.PageIdentity(65);
    try{pages.Edit(65,[](auto& row){row.modelMatrix[0][0]=99.0f;throw std::runtime_error("cancel local edit");});}
    catch(const std::runtime_error&){}
    if(!check(pages.PageIdentity(65)==pageBeforeThrow && pages[65].modelMatrix[0][0]==1.0f,
        "Failed local edit partially modified a published page"))return false;
    auto large=makeScene();large->transforms=pages;auto warmLarge=makeBuilder();
    if(!check(SetFixtureScene(*warmLarge,*large),"Large cross-page input failed warm admission"))return false;
    large->transforms.Edit(129,[&](auto& row){row.transformSlot=large->transforms[0].transformSlot;});
    auto duplicateLarge=makeBuilder();
    if(!check(!SetFixtureScene(*duplicateLarge,*large),"Cached topology accepted a cross-page duplicate slot"))return false;
    large->transforms.Edit(129,[](auto& row){row.transformSlot=129;});
    large->transforms.Edit(65,[](auto& row){row.modelMatrix[0][0]=(std::numeric_limits<float>::quiet_NaN)();});
    auto nonfiniteLarge=makeBuilder();
    if(!check(!SetFixtureScene(*nonfiniteLarge,*large),"Cached dirty page accepted a nonfinite model"))return false;
    large->transforms.Edit(65,[](auto& row){row.modelMatrix[0][0]=1.0f;});
    auto recoveredLarge=makeBuilder();
    if(!check(SetFixtureScene(*recoveredLarge,*large),"Rejected dirty pages did not recover"))return false;
    std::cout<<"TRANSFORM_FRAME_BOUNDARY_PASS sparse_unordered_slots=1 slot_zero=1 frozen_values=1 finite_model=1 rejection_cases="
        <<invalid.size()<<" reject_then_publish=1 sealed_pages=1 cross_page_cached_rejection=1\n";
    return true;
}

bool TestPublishedShadowFrameBoundary()
{
    using namespace VansGraphics;
    const auto check=[](bool accepted,const char* reason)
    {
        if(!accepted)std::cerr<<"SHADOW_FRAME_BOUNDARY_FAIL "<<reason<<'\n';
        return accepted;
    };
    // 使用真实但未分配 GPU 资源的对象；本合同只调用发布 API，不录制或提交 Vulkan 命令。
    static_assert(std::is_trivially_copyable_v<VansRenderShadowDrawInput>,
        "Frozen Shadow inputs must borrow owner bindings without reference-counted copies");
    VansGraphicsShader builtin,custom,pushShader;
    builtin.SetName("Shadow");custom.SetName("ShadowBoundaryCustom");
    pushShader.SetName("ShadowBoundaryPushConstants");pushShader.SetPushConstant(4);
    VansMesh mesh;
    VansMaterial material,other;
    const std::pair<VansMaterialType,bool> globalIndexRules[]{
        {VAN_PBR,true},{VAN_HAIR,true},{VAN_CUSTOM_SHADER,true},{VAN_COAT,true},
        {VAN_SKIN,true},{VAN_CLOTH,true},{VAN_SUBSURFACE,true},{VAN_EMISSIVE,true},
        {VAN_PBR_EMISSIVE,true},{VAN_DECAL,true},{VAN_PBR_TRANSMISSION,true},
        {VAN_GRASS,false},{VAN_POST_PROCESS,false},{VAN_DEFERRED,false},
        {VAN_TRANSPARENT,false},{VAN_WATER,false}
    };
    for(const auto& rule:globalIndexRules)
    {
        material.m_MaterialType=rule.first;
        if(!check(material.RequiresGlobalMaterialIndex()==rule.second,
            "Material owner changed the global material-index type contract"))return false;
    }
    material.m_MaterialType=VAN_PBR;
    material.SetPassShader(VansPass::SHADOW,&builtin);
    const auto originalBinding=material.GetShadowPassBinding();
    if(!check(originalBinding && originalBinding->shader==&builtin && originalBinding->builtinStaticShadow &&
        material.PassShaderBindings().at(VansPass::SHADOW)==originalBinding,
        "Shadow binding did not share the canonical shader resource record"))return false;
    material.SetPassShader(VansPass::GBUFFER,&custom);
    material.SetPassShader(VansPass::PUNCTUAL_SHADOW,&custom);
    const auto originalPunctual=material.GetPunctualShadowPassBinding();
    if(!check(material.PassShaderBindings().at(VansPass::GBUFFER)==originalPunctual,
        "One shader published different records for separate material passes"))return false;
    if(!check(material.GetShadowPassBinding()==originalBinding,
        "Unrelated material pass changed the published Shadow binding"))return false;
    other.SetPassShader(VansPass::SHADOW,&custom);
    other.SetPassShader(VansPass::PUNCTUAL_SHADOW,&builtin);
    const auto customBinding=other.GetShadowPassBinding();
    const auto otherPunctual=other.GetPunctualShadowPassBinding();
    if(!check(customBinding==originalPunctual && otherPunctual==originalBinding,
        "Multiple materials did not borrow one canonical record from each shader"))return false;
    {
        VansMaterial transient;
        transient.SetPassShader(VansPass::SHADOW,&builtin);
        if(!check(transient.GetShadowPassBinding()==originalBinding,
            "Transient material allocated its own shader binding record"))return false;
        transient.SetPassShader(VansPass::SHADOW,nullptr);
    }
    if(!check(originalBinding->shader==&builtin && originalBinding->instancedDrawEligible,
        "Releasing a material invalidated the shader-owned immutable record"))return false;
    material.SwapPassShaders(other);
    if(!check(material.GetShadowPassBinding()==customBinding && other.GetShadowPassBinding()==originalBinding &&
        material.GetPassShader(VansPass::SHADOW)==&custom && !customBinding->builtinStaticShadow &&
        material.GetPunctualShadowPassBinding()==otherPunctual &&
        other.GetPunctualShadowPassBinding()==originalPunctual,
        "Material pass transaction did not swap its typed Shadow binding"))return false;
    material.SetPassShader(VansPass::SHADOW,nullptr);
    if(!check(!material.HasPass(VansPass::SHADOW) && !material.GetShadowPassBinding() &&
        originalBinding->shader==&builtin &&
        customBinding->shader==&custom,
        "Removing a material pass retained a live relation or mutated an older immutable binding"))return false;
    material.SetPassShader(VansPass::SHADOW,&builtin);
    for(const char* pass:{VansPass::SHADOW,VansPass::PUNCTUAL_SHADOW})
    {
        const auto previous=material.PassShaderBindings().at(pass);
        bool rejected=false;
        try{material.SetPassShader(pass,&pushShader);}
        catch(const std::invalid_argument&){rejected=true;}
        if(!check(rejected && material.PassShaderBindings().at(pass)==previous &&
            material.GetPassShader(pass)==previous->shader,
            "Invalid Shadow ABI changed the previously published material pass relation"))return false;
    }

    const auto makeScene=[&]
    {
        auto scene=std::make_unique<VansRenderSceneFrameSnapshot>();
        scene->sceneReady=true;scene->sceneEpoch=71;
        scene->light.prepared=true;scene->light.punctualShadowMapWidth=64;
        scene->punctualShadow.prepared=true;
        scene->punctualShadow.camera.viewportWidth=64;scene->punctualShadow.camera.viewportHeight=64;
        scene->gi.prepared=true;scene->postProcess.prepared=true;scene->materials.prepared=true;
        scene->materials.pbr.elementStride=sizeof(VansBasePBRParam);
        scene->materials.pbr.bytes=std::make_shared<const std::vector<std::uint8_t>>(sizeof(VansBasePBRParam));
        scene->materials.cloth.elementStride=sizeof(VansClothGPUParam);
        scene->materials.treeLeaf.elementStride=sizeof(VansTreeLeafParamsGPU);
        scene->materials.skin.elementStride=sizeof(VansSkinGPUParam);
        scene->materials.custom.elementStride=sizeof(VansCustomMaterialPayload);
        // 留出未参与阴影的源槽，证明源序号并非压紧后的 shadowDraws 下标。
        scene->shadowOpaqueNodeCount=3;scene->shadowHairNodeCount=1;
        for(std::uint32_t index=0;index<2;++index)
        {
            const VansRenderProxyHandle proxy{7u+index,3u+index};
            VansRenderTransformFrameData transform;transform.proxy=proxy;transform.transformSlot=index;
            transform.modelMatrix[3][0]=float(index+1);
            scene->transforms.push_back(transform);
            VansRenderShadowCasterInput caster;caster.proxy=proxy;
            caster.hasBounds=true;
            caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-1),glm::vec3(1),transform.modelMatrix);
            scene->shadowCasters.push_back(caster);
            VansRenderShadowDrawInput draw;
            draw.proxy=proxy;draw.stableOrder=index==0?0u:3u;draw.casterIndex=index;
            draw.transformIndex=index;
            draw.mesh=&mesh;draw.passBinding=material.GetShadowPassBinding();
            draw.resourceBinding=&draw.passBinding->shader->PublishDrawBinding(mesh,
                {reinterpret_cast<VkDescriptorSetLayout>(std::uintptr_t(701))});
            draw.geometry.vertexBuffer=reinterpret_cast<VkBuffer>(std::uintptr_t(101));
            draw.geometry.indexBuffer=reinterpret_cast<VkBuffer>(std::uintptr_t(102));
            draw.geometry.indexCount=6;draw.geometryRevision=mesh.GetGeometryContentRevision();
            draw.instanceData.transformIndex=static_cast<std::int32_t>(index);
            draw.instanceData.materialIndex=0;
            draw.requiresGlobalMaterialIndex=material.RequiresGlobalMaterialIndex();
            draw.worldStaticEligible=true;draw.cascadeStaticEligible=true;
            scene->shadowDraws.push_back(draw);
        }
        return scene;
    };
    const auto makeBuilder=[]
    {
        auto builder=std::make_unique<VansRenderFrameBuilder>(VansRenderFrameId{9},VansLogicFrameId{12},VansSurfaceEpoch{2});
        VansRenderViewSnapshot view;view.viewportWidth=64;view.viewportHeight=64;
        if(!builder->SetView(view)||!builder->SetTiming({}))throw std::runtime_error("Shadow frame fixture initialization failed");
        return builder;
    };
    auto source=makeScene();auto builder=makeBuilder();
    const auto frozenBinding=source->shadowDraws.front().passBinding;
    if(!check(SetFixtureScene(*builder,*source),"Complete Shadow frame was rejected"))return false;
    auto frozen=FinalizeFixtureFrame(*builder);
    if(!check(bool(frozen),"Complete Shadow frame did not finalize"))return false;
    // Main 后续更改源容器和材质绑定，不得改写已发布帧的当前模型、几何和资格。
    source->shadowDraws.Edit(0,[&](auto& row){row.geometry.vertexOffset=256;});
    source->transforms.Edit(source->shadowDraws.front().transformIndex,[&](auto& row){row.modelMatrix[3][0]=99;});
    source->shadowDraws.Edit(0,[&](auto& row){row.worldStaticEligible=false;});
    source->shadowDraws.Edit(0,[&](auto& row){row.requiresGlobalMaterialIndex=false;});
    source->shadowDraws.clear();source->shadowCasters.clear();source->transforms.clear();
    material.SetPassShader(VansPass::SHADOW,&custom);
    if(!check(frozen->Scene().shadowDraws.size()==2 &&
        frozen->Scene().shadowDraws.front().geometry.vertexOffset==0 &&
        frozen->Scene().transforms[frozen->Scene().shadowDraws.front().transformIndex].modelMatrix[3][0]==1 &&
        frozen->Scene().shadowDraws.front().worldStaticEligible &&
        frozen->Scene().shadowDraws.front().requiresGlobalMaterialIndex &&
        frozen->Scene().shadowDraws.front().passBinding==frozenBinding &&
        frozenBinding->shader==&builtin && material.GetShadowPassBinding()->shader==&custom,
        "Main mutation changed an already published Shadow frame"))return false;
    material.SetPassShader(VansPass::SHADOW,&builtin);
    const VansMaterialPassBinding unsupportedPush{&pushShader,false,false};
    const VansMaterialPassBinding missingShader;
    using Mutation=std::function<void(VansRenderSceneFrameSnapshot&)>;
    const std::vector<std::pair<const char*,Mutation>> invalid{
        {"missing binding",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.passBinding=nullptr;});}},
        {"null shader",[&](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.passBinding=&missingShader;});}},
        {"missing published resource",[](auto& s){s.shadowDraws.Edit(0,[](auto& row){row.resourceBinding=nullptr;});}},
        {"missing mesh",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.mesh=nullptr;});}},
        {"missing vertex buffer",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.geometry.vertexBuffer=VK_NULL_HANDLE;});}},
        {"missing index buffer",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.geometry.indexBuffer=VK_NULL_HANDLE;});}},
        {"empty geometry",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.geometry.indexCount=0;});}},
        {"invalid transform slot",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.instanceData.transformIndex=-1;});}},
        {"transform slot association",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.instanceData.transformIndex=1;});}},
        {"invalid material slot",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.requiresGlobalMaterialIndex=true;});s.shadowDraws.Edit(0,[&](auto& row){row.instanceData.materialIndex=-1;});}},
        {"caster range",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.casterIndex=2;});}},
        {"caster association",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.casterIndex=1;});}},
        {"stale proxy generation",[](auto& s){s.shadowDraws.Edit(0,[](auto& row){++row.proxy.generation;});}},
        {"missing current transform",[](auto& s){s.transforms.erase(s.transforms.begin());}},
        {"transform range",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.transformIndex=2;});}},
        {"transform association",[](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.transformIndex=1;});}},
        {"source range",[](auto& s){s.shadowDraws.Edit(1,[&](auto& row){row.stableOrder=4;});}},
        {"duplicate source",[](auto& s){s.shadowDraws.Edit(1,[&](auto& row){row.stableOrder=s.shadowDraws[0].stableOrder;});}},
        {"unordered sources",[](auto& s){auto a=s.shadowDraws[0];s.shadowDraws.Set(0,s.shadowDraws[1]);s.shadowDraws.Set(1,a);}},
        {"push constant interface",[&](auto& s){s.shadowDraws.Edit(0,[&](auto& row){row.passBinding=&unsupportedPush;});}}
    };
    for(const auto& entry:invalid)
    {
        auto malformed=makeScene();auto warm=makeBuilder();
        if(!check(SetFixtureScene(*warm,*malformed),"Warm Shadow publication failed"))return false;
        entry.second(*malformed);
        auto admission=makeBuilder();
        if(!check(!SetFixtureScene(*admission,std::move(*malformed)),entry.first))return false;
        // 拒绝不得占有帧槽或污染 builder，下一合法输入仍可完整发布。
        auto valid=makeScene();
        if(!check(SetFixtureScene(*admission,std::move(*valid)) && bool(FinalizeFixtureFrame(*admission)),
            "Rejected Shadow input partially committed publication"))return false;
    }
    const std::pair<VansRenderProxyHandle,VansRenderProxyHandle> distinctCasterIdentities[]{
        {{7u,4u},{7u,3u}},
        {{7u,65539u},{7u,3u}},
        {{65543u,3u},{7u,3u}},
        {{7u,UINT32_MAX},{7u,1u}}
    };
    for(const auto& identities:distinctCasterIdentities)
    {
        auto scene=makeScene();
        const VansRenderProxyHandle handles[]{identities.first,identities.second};
        for(std::size_t index=0;index<2;++index)
        {
            scene->shadowCasters.Edit(index,[&](auto& row){row.proxy=handles[index];});
            scene->shadowDraws.Edit(index,[&](auto& row){row.proxy=handles[index];});
            scene->transforms.Edit(index,[&](auto& row){row.proxy=handles[index];});
        }
        auto admission=makeBuilder();
        if(!check(SetFixtureScene(*admission,std::move(*scene)),
            "Distinct complete caster identities collided during admission"))return false;
        auto accepted=FinalizeFixtureFrame(*admission);
        if(!check(accepted && accepted->Scene().shadowCasters[0].proxy==identities.first &&
            accepted->Scene().shadowCasters[1].proxy==identities.second,
            "Caster identity validation changed published source order"))return false;
    }
    for(bool duplicate:{false,true})
    {
        auto malformed=makeScene();
        // 未被 draw 使用的表项也必须校验；重复 key 与原项隔着另一合法 caster。
        auto extra=malformed->shadowCasters.front();
        if(!duplicate)extra.proxy={};
        malformed->shadowCasters.push_back(extra);
        auto admission=makeBuilder();
        if(!check(!SetFixtureScene(*admission,std::move(*malformed)),
            duplicate ? "A duplicate complete caster identity was accepted" : "An invalid caster identity was accepted"))return false;
        auto valid=makeScene();
        if(!check(SetFixtureScene(*admission,std::move(*valid)) && bool(FinalizeFixtureFrame(*admission)),
            "Rejected caster identities partially committed publication"))return false;
    }
    auto plainShadow=makeScene();
    material.m_MaterialType=VAN_GRASS;
    for(std::size_t index=0;index<plainShadow->shadowDraws.size();++index)
    {
        auto draw=plainShadow->shadowDraws[index];
        draw.requiresGlobalMaterialIndex=material.RequiresGlobalMaterialIndex();
        draw.instanceData.materialIndex=-1;
        plainShadow->shadowDraws.Set(index,draw);
    }
    auto plainAdmission=makeBuilder();
    if(!check(SetFixtureScene(*plainAdmission,std::move(*plainShadow)) &&
        bool(FinalizeFixtureFrame(*plainAdmission)),
        "A plain Shadow pass with no global material-index requirement rejected slot -1"))return false;
    material.m_MaterialType=VAN_PBR;
    auto punctualOnly=makeScene();
    material.m_MaterialType=VAN_POST_PROCESS;
    for(std::size_t index=0;index<punctualOnly->shadowDraws.size();++index)
    {
        auto draw=punctualOnly->shadowDraws[index];
        draw.passBinding=nullptr;draw.resourceBinding=nullptr;draw.punctualPassBinding=material.GetPunctualShadowPassBinding();
        draw.punctualResourceBinding=&draw.punctualPassBinding->shader->PublishDrawBinding(mesh,
            {reinterpret_cast<VkDescriptorSetLayout>(std::uintptr_t(701))});
        draw.worldStaticEligible=false;draw.cascadeStaticEligible=false;
        draw.requiresGlobalMaterialIndex=material.RequiresGlobalMaterialIndex();
        draw.instanceData.materialIndex=-1;
        punctualOnly->shadowDraws.Set(index,draw);
    }
    auto punctualAdmission=makeBuilder();
    if(!check(SetFixtureScene(*punctualAdmission,std::move(*punctualOnly)) &&
        bool(FinalizeFixtureFrame(*punctualAdmission)),
        "A valid Punctual-only source without a global material index was rejected"))return false;
    // draw 页未修改时，引用拓扑变化仍须使跨表证明失效。
    const std::vector<std::pair<const char*,Mutation>> dependencyChanges{
        {"cached transform association",[](auto& s){s.transforms.Edit(0,[](auto& row){row.proxy.generation+=1;});}},
        {"cached transform slot",[](auto& s){s.transforms.Edit(0,[](auto& row){row.transformSlot=99;});}},
        {"cached caster association",[](auto& s){s.shadowCasters.Edit(0,[](auto& row){row.proxy.generation+=1;});}},
        {"cached dynamic caster",[](auto& s){s.shadowCasters.Edit(0,[](auto& row){row.dynamic=true;});}},
        {"cached missing bounds",[](auto& s){s.shadowCasters.Edit(0,[](auto& row){row.hasBounds=false;});}},
        {"cached source capacity",[](auto& s){s.shadowOpaqueNodeCount=1;s.shadowHairNodeCount=0;}}
    };
    material.m_MaterialType=VAN_PBR;
    for(const auto& change:dependencyChanges)
    {
        auto scene=makeScene();auto warm=makeBuilder();
        if(!check(SetFixtureScene(*warm,*scene),"Dependency warm admission failed"))return false;
        const auto drawPage=scene->shadowDraws.PageIdentity(0);
        change.second(*scene);auto changedAdmission=makeBuilder();
        if(!check(scene->shadowDraws.PageIdentity(0)==drawPage && !SetFixtureScene(*changedAdmission,*scene),change.first))return false;
    }
    auto valuesOnly=makeScene();auto valueWarm=makeBuilder();
    if(!check(SetFixtureScene(*valueWarm,*valuesOnly),"Value warm admission failed"))return false;
    auto valueFrozen=FinalizeFixtureFrame(*valueWarm);
    const auto unchangedDrawPage=valuesOnly->shadowDraws.PageIdentity(0);
    valuesOnly->transforms.Edit(0,[](auto& row){row.modelMatrix[3][0]=8.0f;});
    valuesOnly->shadowCasters.Edit(0,[](auto& row){row.bounds.aabb.min.x-=1.0f;});
    auto changedValueAdmission=makeBuilder();
    if(!check(SetFixtureScene(*changedValueAdmission,*valuesOnly) && valuesOnly->shadowDraws.PageIdentity(0)==unchangedDrawPage &&
        valueFrozen->Scene().transforms[0].modelMatrix[3][0]==1.0f,
        "Pure model/bounds updates changed the frozen draw page or old model"))return false;

    const auto& opaqueBinding=builtin.PublishDrawBinding(mesh,
        {reinterpret_cast<VkDescriptorSetLayout>(std::uintptr_t(701))});
    const auto makeOpaqueScene=[&]
    {
        auto scene=makeScene();
        const auto& shadow=scene->shadowDraws[0];
        VansRenderOpaqueDrawInput draw;
        draw.proxy=shadow.proxy;draw.stableOrder=0;draw.transformIndex=shadow.transformIndex;
        draw.mesh=shadow.mesh;draw.resourceBinding=&opaqueBinding;draw.geometry=shadow.geometry;
        draw.geometryRevision=shadow.geometryRevision;draw.instanceData=shadow.instanceData;draw.requiresGlobalMaterialIndex=true;
        scene->opaqueDraws.push_back(draw);return scene;
    };
    const std::vector<std::pair<const char*,Mutation>> opaqueInvalid{
        {"opaque missing resource",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.resourceBinding=nullptr;});}},
        {"opaque missing mesh",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.mesh=nullptr;});}},
        {"opaque invalid geometry",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.geometry.indexCount=0;});}},
        {"opaque transform index",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.transformIndex=2;});}},
        {"opaque transform association",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.transformIndex=1;});}},
        {"opaque transform slot",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.instanceData.transformIndex=99;});}},
        {"opaque material slot",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.instanceData.materialIndex=-1;});}},
        {"opaque source range",[](auto& s){s.opaqueDraws.Edit(0,[](auto& row){row.stableOrder=3;});}},
        {"opaque duplicate source",[](auto& s){s.opaqueDraws.push_back(s.opaqueDraws[0]);}},
        {"opaque old source capacity",[](auto& s){s.shadowDraws.clear();s.shadowOpaqueNodeCount=0;}}
    };
    for(const auto& change:opaqueInvalid)
    {
        auto scene=makeOpaqueScene();auto warm=makeBuilder();
        if(!check(SetFixtureScene(*warm,*scene),"Opaque warm admission failed"))return false;
        change.second(*scene);auto reject=makeBuilder();
        if(!check(!SetFixtureScene(*reject,*scene),change.first))return false;
    }
    std::cout<<"SHADOW_FRAME_BOUNDARY_PASS frozen_values=1 immutable_binding=1 canonical_swap=1 rejection_cases="
        <<invalid.size()<<" cached_dependency_cases="<<dependencyChanges.size()<<" opaque_rejection_cases="<<opaqueInvalid.size()<<" reject_then_publish=1 material_index_contract=1 shader_owned_binding=1 caster_identity_cases=4 caster_duplicate_rejected=1 caster_invalid_rejected=1 draw_bytes="<<sizeof(VansRenderShadowDrawInput)<<"\n";
    return true;
}

bool TestResourceValidationCallLocalCachesAndOwnedDiagnostics()
{
    using namespace VansGraphics;
    VansResourceStateTracker tracker;
    std::string error;
    std::vector<VansFrameSubmitNode> nodes(3);
    nodes[0].name = "ProducerCompute";
    nodes[0].queue = VansQueueRole::Compute;
    nodes[0].signals = { VansSyncPoint::VegetationReady };
    nodes[1].name = "ReaderGraphics";
    nodes[1].queue = VansQueueRole::Graphics;
    nodes[1].waits = { { VansSyncPoint::VegetationReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT } };
    nodes[1].signals = { VansSyncPoint::DepthReady };
    nodes[2].name = "RewriteCompute";
    nodes[2].queue = VansQueueRole::Compute;
    nodes[2].waits = { { VansSyncPoint::DepthReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT } };
    const std::string prefix = "ResourceValidation_long_owned_diagnostic_name_";
    for (size_t index = 0; index < 96; ++index)
    {
        const std::string name = prefix + std::to_string(index);
        const auto physical = VansPhysicalResourceIdentity::ForBuffer(
            reinterpret_cast<VkBuffer>(uintptr_t(1000 + index)));
        nodes[0].resources.push_back({ name, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false, physical });
        nodes[1].resources.push_back({ name, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false, physical });
        nodes[2].resources.push_back({ name, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false, physical });
    }
    if (!tracker.ValidateAndBuild(nodes, &error) || tracker.GetStates().size() != 96) return false;
    // 输入在这里销毁；已发布的诊断必须独占数据。
    nodes.clear();
    nodes.shrink_to_fit();
    for (size_t index = 0; index < tracker.GetStates().size(); ++index)
    {
        const auto& state = tracker.GetStates()[index];
        if (state.name != prefix + std::to_string(index) || state.lastNode != "RewriteCompute" ||
            state.lastStages != VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT || state.lastAccess != VK_ACCESS_SHADER_WRITE_BIT ||
            !state.lastAccessWasWrite || !state.persistent || state.hostReadable) return false;
    }
    if (tracker.BuildDebugSummary().find(prefix + "95") == std::string::npos) return false;
    // 修改后的图不能复用上次调用的可达结果。
    nodes.resize(2);
    nodes[0].name = "ChangedProducer";
    nodes[0].queue = VansQueueRole::Compute;
    nodes[1].name = "ChangedReader";
    nodes[1].queue = VansQueueRole::Graphics;
    const auto physical = VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(2000)));
    nodes[0].resources = { { "ChangedResource", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false, physical } };
    nodes[1].resources = { { "ChangedResource", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false, physical } };
    if (tracker.ValidateAndBuild(nodes, &error) || error.find("cross-queue resource hazard") == std::string::npos) return false;
    if (tracker.GetStates().size() != 1 || tracker.GetStates()[0].name != "ChangedResource" || tracker.GetStates()[0].persistent) return false;
    nodes[0].signals = { VansSyncPoint::VegetationReady };
    nodes[1].waits = { { VansSyncPoint::VegetationReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT } };
    if (!tracker.ValidateAndBuild(nodes, &error)) return false;
    nodes[1].resources[0].physical = VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(2001)));
    if (tracker.ValidateAndBuild(nodes, &error) || error.find("inconsistent physical resource identity") == std::string::npos) return false;
    nodes.clear();
    if (!tracker.ValidateAndBuild(nodes, &error) || !tracker.GetStates().empty()) return false;
    nodes.resize(1);
    nodes[0].name = "InvalidAfterEmpty";
    nodes[0].resources = { { "NoAccess", 0, 0 } };
    if (tracker.ValidateAndBuild(nodes, &error) || !tracker.GetStates().empty()) return false;
    return true;
}
bool TestShadowStatePublication()
{
    using namespace VansGraphics;
    VansShadowDrawStateStore store;
    VansPreparedGraphicsDrawBinding native;
    native.pipeline=reinterpret_cast<VkPipeline>(std::uintptr_t{1});
    native.pipelineLayout=reinterpret_cast<VkPipelineLayout>(std::uintptr_t{2});native.pipelineHash=7;
    const std::vector<VkDescriptorSet> sets{reinterpret_cast<VkDescriptorSet>(std::uintptr_t{3})};
    VansGeometryKey geometry;geometry.indexCount=9;
    geometry.vertexBuffer=reinterpret_cast<VkBuffer>(std::uintptr_t{4});
    geometry.indexBuffer=reinterpret_cast<VkBuffer>(std::uintptr_t{5});
    std::array<VansRenderShadowDrawInput,6> inputs;
    store.BeginPublish(inputs.size(),true);
    for(std::uint32_t i=0;i<inputs.size();++i)
    {
        auto& input=inputs[i];input.proxy={i+1,1};input.stableOrder=10-i;
        input.geometryRevision=1;input.instanceData={static_cast<int>(100+i),static_cast<int>(20+i),i,0};
        auto mesh=geometry;if(i>=4)mesh.firstIndex=3;
        store.Publish(i,input,native,sets,mesh,100);store.SetStatic(i,i%2==0);
    }
    store.EndPublish();
    if(store.GroupCount()!=2)return false;
    const auto original=store.Content(0);
    VansShadowDrawSubmissionList submission;
    const std::vector<std::uint32_t> selected{0,1,2,3,4,5};
    store.Build(selected,false,8,submission);
    if(submission.batches.size()!=2 || submission.staticBatches.size()!=3 || submission.dynamicBatches.size()!=3)return false;
    // 以旧公共排序语义独立构造参考：完整 state 顺序及组内 stableOrder 均须相同。
    VansDrawSubmissionList reference;
    for(const auto index:selected)
    {
        const auto& input=inputs[index];VansDrawPacket packet;
        packet.pipeline=native.pipeline;packet.pipelineLayout=native.pipelineLayout;packet.pipelineHash=native.pipelineHash;
        packet.SetDescriptorSets(sets);packet.geometry=geometry;if(index>=4)packet.geometry.firstIndex=3;
        packet.instanceData=input.instanceData;packet.instanceData.passUser0=8;packet.stableOrder=input.stableOrder;
        reference.packets.push_back(packet);
    }
    VansDrawSubmission::SortPackets(VansDrawSortPolicy::State,reference);VansDrawSubmission::BuildBatches(reference);
    if(reference.instanceData.size()!=submission.instanceData.size())return false;
    for(std::size_t i=0;i<reference.instanceData.size();++i)
        if(std::memcmp(&reference.instanceData[i],&submission.instanceData[i],sizeof(VansDrawInstanceDataGPU)))return false;
    for(std::size_t i=0;i<reference.batches.size();++i)
        if(submission.batches[i].instanceCount!=reference.batches[i].instanceCount ||
            !(submission.batches[i].state->geometry==reference.packets[reference.batches[i].packetIndex].geometry))return false;
    const auto* shared=submission.batches[0].state;
    store.Build({3,2,1,0},true,9,submission);
    if(submission.batches.size()!=1 || submission.batches[0].state!=shared || !submission.staticBatches.empty() ||
        submission.instanceData.size()!=2 || submission.instanceData[0].transformIndex!=103 ||
        submission.instanceData[1].transformIndex!=101 || submission.instanceData[0].passUser0!=9)return false;
    // unchanged 页、实例更新、native 重建、generation 复用都在 owner 边界更新内容版本。
    store.BeginPublish(inputs.size(),false);store.Publish(0,inputs[0],native,sets,geometry,100);store.EndPublish();
    if(!(store.Content(0)==original))return false;
    inputs[0].instanceData.materialIndex=99;
    store.BeginPublish(inputs.size(),false);store.Publish(0,inputs[0],native,sets,geometry,100);store.EndPublish();
    const auto material=store.Content(0);if(material==original)return false;
    const std::vector<VkDescriptorSet> otherSlot{reinterpret_cast<VkDescriptorSet>(std::uintptr_t{30})};
    store.BeginPublish(inputs.size(),false);store.Publish(0,inputs[0],native,otherSlot,geometry,100,1);store.EndPublish();
    if(!(store.Content(0)==material))return false;
    store.Build({0},false,2,submission,1);
    if(submission.batches.size()!=1 || submission.batches[0].state->descriptorSets!=otherSlot)return false;
    store.Build({0},false,3,submission,0);
    if(submission.batches[0].state->descriptorSets!=sets)return false;

    native.pipeline=reinterpret_cast<VkPipeline>(std::uintptr_t{6});
    store.BeginPublish(inputs.size(),false);store.Publish(0,inputs[0],native,sets,geometry,100);store.EndPublish();
    const auto pipeline=store.Content(0);if(pipeline==material || store.GroupCount()!=4)return false;
    ++inputs[0].proxy.generation;
    store.BeginPublish(inputs.size(),false);store.Publish(0,inputs[0],native,sets,geometry,100);store.SetStatic(0,false);store.EndPublish();
    if(store.Content(0)==pipeline || store.IsStatic(0))return false;
    store.BeginPublish(inputs.size(),false);store.Remove(0);store.EndPublish();
    if(store.GroupCount()!=2)return false;
    store.BeginPublish(inputs.size(),true);store.Publish(0,inputs[0],native,sets,geometry,100);store.EndPublish();
    if(store.Content(0)==pipeline || store.GroupCount()!=1)return false;
    std::cout<<"SHADOW_STATE_PUBLICATION_PASS shared_groups=1 stable_order=1 dynamic_only=1 content_revisions=1 retirement=1\n";
    return true;
}

}

bool TestFrameSubmitRetirementContract()
{
    if (!TestFrameEndImageRetirement()) return false;
    if (!TestPublishedTransformSlotFrameBoundary() || !TestPublishedShadowFrameBoundary() ||
        !TestResourceValidationCallLocalCachesAndOwnedDiagnostics() || !TestShadowStatePublication())
    {
        std::cerr << "Published frame, resource validation or shared shadow state contract failed" << std::endl;
        return false;
    }
	using namespace VansGraphics;
    {
        VansShadowCasterStability stability;stability.ResetForScene(17);
        const VansRenderProxyHandle proxy{4,2};
        const glm::mat4 original(1.0f);auto moved=original;moved[3][0]=5;
        // Preview 对尚未确认的多个姿态都不得初始化或污染历史。
        if (!stability.Preview(proxy,original) || !stability.Preview(proxy,moved) ||
            !stability.Observe(proxy,original) || stability.Preview(proxy,moved) ||
            !stability.Preview(proxy,original)) return false;
        if (stability.Preview(proxy,moved) || !stability.Preview(proxy,original)) return false;
        if (stability.Observe(proxy,moved) || stability.Preview(proxy,original) ||
            stability.Observe(proxy,moved)) return false;
        const VansRenderProxyHandle next{4,3};
        if (!stability.Preview(next,original) || !stability.Preview(next,moved) ||
            !stability.Observe(next,moved) || !stability.Observe(next,moved) ||
            !stability.Preview(next,moved)) return false;
        std::cout<<"CSM_STABILITY_PREVIEW_PASS preview=readonly observe=confirmed repeat=idempotent\n";
    }
    {
        VansShadowCasterStability stability;
        stability.ResetForScene(1);
        const VansRenderProxyHandle first{3,1},other{4,1};
        const glm::mat4 original(1.0f);auto moved=original;moved[3][0]=2.0f;
        if (stability.Observe({},original) || !stability.Observe(first,original) ||
            !stability.Observe(first,original) || !stability.Observe(other,original)) return false;
        if (stability.Observe(first,moved) || stability.Observe(first,original) ||
            !stability.Observe(other,original)) return false;
        // 运动当帧必须让静态集合的完整键改变，避免保留旧位置的遮挡。
        VansVKCascadeShadowReuse cache;VansVKCascadeShadowKey key;
        key.casters={{1,1},{2,1}};
        if (!cache.Stage(0,key,1)) return false;cache.Commit(1);
        key.casters.erase(key.casters.begin());
        if (!cache.Stage(0,key,2)) return false;cache.Commit(2);
        if (cache.Stage(0,key,3)) return false;
        if (!stability.Observe({3,2},moved)) return false;
        stability.ResetForScene(2);
        if (!stability.Observe(first,original) || !stability.Observe(first,original)) return false;
        const auto originalPose=stability.ObserveSettled(first,original);
        if (!originalPose || stability.ObserveSettled(first,original)!=originalPose ||
            stability.ObserveSettled(first,moved)) return false;
        for (unsigned i=0;i<15;++i)
            if (stability.ObserveSettled(first,moved)) return false;
        const auto movedPose=stability.ObserveSettled(first,moved);
        if (!movedPose || movedPose==originalPose ||
            stability.ObserveSettled(first,moved)!=movedPose ||
            stability.ObserveSettled(first,original)) return false;
        for (unsigned i=0;i<15;++i)
            if (stability.ObserveSettled(first,original)) return false;
        if (stability.ObserveSettled(first,original)!=originalPose ||
            stability.ObserveSettled({3,2},moved)!=movedPose) return false;
        stability.ResetForScene(3);
        if (stability.ObserveSettled(first,moved)!=movedPose) return false;
    }
    {
        VansVKCascadeShadowReuse cache;VansVKCascadeShadowKey key;
        key.casters={{7,1}};
        if (!cache.Stage(0,key,10)) return false;
        cache.Commit(9);
        if (!cache.Stage(0,key,10)) return false;
        cache.Commit(10);
        if (cache.Stage(0,key,11)) return false;
        auto changed=key;++changed.casters[0].revision;
        if (!cache.Stage(0,changed,11)) return false;
        cache.Invalidate();cache.Commit(11);
        if (!cache.Stage(0,key,12)) return false;
        cache.Commit(12);changed=key;++changed.casters[0].revision;
        if (!cache.Stage(0,changed,13)) return false;
        cache.Commit(13);++changed.imageGeneration;
        if (!cache.Stage(0,changed,14)) return false;
        cache.Commit(14);changed.viewProjection[2][2]=0.5f;
        if (!cache.Stage(0,changed,15)) return false;
        cache.Commit(15);++changed.casters[0].revision;
        if (!cache.Stage(0,changed,16)) return false;
        cache.Commit(16);if (!cache.Stage(1,key,17)) return false;
        cache.Commit(17);cache.InvalidateView(0);
        if (cache.Stage(1,key,18) || !cache.Stage(0,changed,18)) return false;
        VansVKCascadeShadowReuse completeKey;
        if (!completeKey.Stage(0,key,1)) return false;completeKey.Commit(1);
        auto generation=key;++generation.casters[0].revision;
        if (!completeKey.Stage(0,generation,2)) return false;completeKey.Commit(2);
        auto pipeline=generation;++pipeline.casters[0].revision;
        if (!completeKey.Stage(0,pipeline,3)) return false;completeKey.Commit(3);
        auto geometry=pipeline;++geometry.casters[0].stableOrder;
        if (!completeKey.Stage(0,geometry,4)) return false;
        completeKey.InvalidateView(0);completeKey.Commit(4);
        if (!completeKey.Stage(0,geometry,5)) return false;
    }

	struct Calls
	{
		int submit = 0, wait = 0, reset = 0, idle = 0, created = 0, destroyed = 0, failSubmit = 0;
		int timelineSubmits = 0, timelineCreated = 0;
		int crossFrameWaits = 0;
		VkResult failSubmitResult = VK_ERROR_OUT_OF_HOST_MEMORY;
		VkResult waitResult = VK_SUCCESS;
		VkSemaphore crossFrameWaitSemaphore = VK_NULL_HANDLE;
		uint64_t crossFrameWaitValue = 0;
		VkPipelineStageFlags crossFrameWaitStages = 0;
		bool timelinePayloadValid = true;
		std::vector<VkFence> pendingFences, waitedFences;
		VkBool32 waitAll = VK_FALSE;
        std::vector<std::vector<VkCommandBuffer>> parts;
        std::vector<std::uint32_t> partWaits,partBinarySignals;
		int invalidFenceReuse = 0, invalidFenceReset = 0;
	};
	static Calls calls;
	calls = {};
	struct RestoreFunctions
	{
		PFN_vkQueueSubmit submit = VansGraphics::vkQueueSubmit;
		PFN_vkWaitForFences wait = VansGraphics::vkWaitForFences;
		PFN_vkGetFenceStatus status = VansGraphics::vkGetFenceStatus;
		PFN_vkResetFences reset = VansGraphics::vkResetFences;
		PFN_vkDeviceWaitIdle idle = VansGraphics::vkDeviceWaitIdle;
		PFN_vkCreateSemaphore create = VansGraphics::vkCreateSemaphore;
		PFN_vkDestroySemaphore destroy = VansGraphics::vkDestroySemaphore;
		~RestoreFunctions()
		{
			VansGraphics::vkQueueSubmit = submit; VansGraphics::vkWaitForFences = wait; VansGraphics::vkResetFences = reset;
			VansGraphics::vkGetFenceStatus = status;
			VansGraphics::vkDeviceWaitIdle = idle; VansGraphics::vkCreateSemaphore = create; VansGraphics::vkDestroySemaphore = destroy;
		}
	} restore;
	VansGraphics::vkQueueSubmit = [](VkQueue, uint32_t submitCount, const VkSubmitInfo* submits, VkFence fence) -> VkResult
	{
		for (uint32_t i = 0; i < submitCount; ++i)
		{
            std::vector<VkCommandBuffer> part;
            if(submits[i].commandBufferCount)part.assign(submits[i].pCommandBuffers,submits[i].pCommandBuffers+submits[i].commandBufferCount);
            calls.parts.push_back(std::move(part));calls.partWaits.push_back(submits[i].waitSemaphoreCount);
            std::uint32_t binary=submits[i].signalSemaphoreCount;
            if(submits[i].pNext)
            {
                const auto* values=static_cast<const VkTimelineSemaphoreSubmitInfo*>(submits[i].pNext);binary=0u;
                for(std::uint32_t j=0u;j<values->signalSemaphoreValueCount;++j)binary+=values->pSignalSemaphoreValues[j]==0u;
            }
            calls.partBinarySignals.push_back(binary);
			if (submits[i].pNext == nullptr)
				continue;
			++calls.timelineSubmits;
			const auto* values = static_cast<const VkTimelineSemaphoreSubmitInfo*>(submits[i].pNext);
			const bool matchedCounts =
				values->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO &&
				values->waitSemaphoreValueCount == submits[i].waitSemaphoreCount &&
				values->signalSemaphoreValueCount == submits[i].signalSemaphoreCount;
			const bool mixedValues = values->waitSemaphoreValueCount == 2 &&
				values->signalSemaphoreValueCount == 2 &&
				values->pWaitSemaphoreValues[0] == 0 && values->pWaitSemaphoreValues[1] == 17 &&
				values->pSignalSemaphoreValues[0] == 0 && values->pSignalSemaphoreValues[1] == 18;
			const bool queueTimelineValues = values->waitSemaphoreValueCount == 0 &&
				values->signalSemaphoreValueCount == 1 && values->pSignalSemaphoreValues[0] > 0;
			const bool crossFrameValues = values->waitSemaphoreValueCount == 1 &&
				values->signalSemaphoreValueCount == 1 &&
				values->pWaitSemaphoreValues[0] > 0 &&
				values->pSignalSemaphoreValues[0] > 0;
			if (crossFrameValues)
			{
				++calls.crossFrameWaits;
				calls.crossFrameWaitSemaphore = submits[i].pWaitSemaphores[0];
				calls.crossFrameWaitValue = values->pWaitSemaphoreValues[0];
				calls.crossFrameWaitStages = submits[i].pWaitDstStageMask[0];
			}
			calls.timelinePayloadValid = calls.timelinePayloadValid && matchedCounts &&
                (mixedValues || queueTimelineValues || crossFrameValues ||
                    (values->waitSemaphoreValueCount==1u && values->signalSemaphoreValueCount==1u &&
                     values->pWaitSemaphoreValues[0]==0u && values->pSignalSemaphoreValues[0]>0u) ||
                    (values->waitSemaphoreValueCount==0u && values->signalSemaphoreValueCount==2u &&
                     values->pSignalSemaphoreValues[0]==0u && values->pSignalSemaphoreValues[1]>0u));
		}
		const auto result=++calls.submit == calls.failSubmit ? calls.failSubmitResult : VK_SUCCESS;
		if(result==VK_SUCCESS && fence!=VK_NULL_HANDLE)
		{
			if(std::find(calls.pendingFences.begin(),calls.pendingFences.end(),fence)!=calls.pendingFences.end())
			{ ++calls.invalidFenceReuse;return VK_ERROR_VALIDATION_FAILED_EXT; }
			calls.pendingFences.push_back(fence);
		}
		return result;
	};
	VansGraphics::vkWaitForFences = [](VkDevice, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t) -> VkResult
	{
		++calls.wait;calls.waitAll=all;calls.waitedFences.assign(fences,fences+count);
		if(calls.waitResult==VK_SUCCESS)
			for(auto fence:calls.waitedFences)
				calls.pendingFences.erase(std::remove(calls.pendingFences.begin(),calls.pendingFences.end(),fence),calls.pendingFences.end());
		return calls.waitResult;
	};
	VansGraphics::vkResetFences = [](VkDevice, uint32_t count, const VkFence* fences) -> VkResult
	{
		++calls.reset;
		for(uint32_t i=0;i<count;++i)
			if(std::find(calls.pendingFences.begin(),calls.pendingFences.end(),fences[i])!=calls.pendingFences.end())
			{ ++calls.invalidFenceReset;return VK_ERROR_VALIDATION_FAILED_EXT; }
		return VK_SUCCESS;
	};
	VansGraphics::vkDeviceWaitIdle = [](VkDevice) -> VkResult
	{ ++calls.idle;calls.pendingFences.clear();return VK_SUCCESS; };
	VansGraphics::vkCreateSemaphore = [](VkDevice, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks*, VkSemaphore* result) -> VkResult
	{
		if (info->pNext != nullptr)
		{
			const auto* type = static_cast<const VkSemaphoreTypeCreateInfo*>(info->pNext);
			if (type->sType != VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO ||
				type->semaphoreType != VK_SEMAPHORE_TYPE_TIMELINE || type->initialValue != 0)
				return VK_ERROR_INITIALIZATION_FAILED;
			++calls.timelineCreated;
		}
		*result = reinterpret_cast<VkSemaphore>(uintptr_t(100 + ++calls.created));
		return VK_SUCCESS;
	};
	VansGraphics::vkDestroySemaphore = [](VkDevice, VkSemaphore, const VkAllocationCallbacks*) { ++calls.destroyed; };
	VansFrameSubmitOrchestrator graph;
	graph.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)), reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	const auto build = [&](uintptr_t producerFence=6u,uintptr_t consumerFence=7u)
	{
		graph.Reset();
		VansFrameSubmitNode producer;
		producer.name = "Producer";
		producer.queue = VansQueueRole::Compute;
		producer.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(4))};
		producer.signals = {VansSyncPoint::TileLightReady};
		producer.fence = reinterpret_cast<VkFence>(producerFence);
		graph.AddNode(std::move(producer));
		VansFrameSubmitNode consumer;
		consumer.name = "Consumer";
		consumer.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(5))};
		consumer.waits = {{VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT}};
		consumer.fence = reinterpret_cast<VkFence>(consumerFence);
		graph.AddNode(std::move(consumer));
	};
	build();
	bool valid = graph.Execute() && graph.HasPendingWork() && calls.wait == 0 && calls.created == 1;
    VansSSGIHistory screenHistory;
    screenHistory.PrepareFrame(16,9,{});
    const bool firstOutcome=graph.ConsumeSubmittedWorkForOutcome();
    screenHistory.ResolveRecordedFrame(true,firstOutcome);
    const auto acceptedWrite=screenHistory.WriteIndex();
    // 复现真实宿主次序：成功结算后，下一帧 PrepareRenderingFrame 会先做空取消。
    screenHistory.ResolveRecordedFrame(false,graph.ConsumeSubmittedWorkForOutcome());
    valid=valid && firstOutcome && screenHistory.HasHistory() && screenHistory.WriteIndex()==acceptedWrite &&
        graph.HasSubmittedNodes() && graph.HasPendingWork() && calls.wait==0 && calls.reset==0;
	build(16u,17u); // 下一张图已改用另一组 Fence；待退役集必须仍属于上一张图。
    valid=valid && !graph.ConsumeSubmittedWorkForOutcome();
	valid = valid && !graph.Execute() && graph.HasPendingWork() && calls.destroyed == 0;
	valid = valid && graph.WaitForCompletion() && !graph.HasPendingWork() && calls.wait == 1 && calls.reset == 0;
	valid = valid && calls.waitAll==VK_TRUE && calls.waitedFences==std::vector<VkFence>{
		reinterpret_cast<VkFence>(uintptr_t(6)),reinterpret_cast<VkFence>(uintptr_t(7))} && calls.pendingFences.empty();
	valid = valid && graph.Execute() && calls.created == 1; // 已完成的边才复用。
	valid = valid && graph.WaitForCompletion();
	build();
	calls.failSubmit = calls.submit + 2; // 生产者成功，消费者失败；可能已 signal 的边必须销毁。
	valid = valid && !graph.Execute() && !graph.HasPendingWork() && calls.idle == 1 && calls.destroyed == 1;
	build();
	calls.failSubmit = 0;
	valid = valid && graph.Execute() && calls.created == 2;
	graph.Shutdown(); // 关闭也必须等待最后一张提交图。
	const bool singleGraphContract = valid && calls.wait == 3 && calls.destroyed == 2 &&
		calls.timelineSubmits == 0 && calls.invalidFenceReuse==0 && calls.invalidFenceReset==0 && calls.pendingFences.empty();

	// Two frame slots may keep independent submit graphs pending on the same device.
	calls = {};
	VansFrameSubmitOrchestrator firstSlot;
	VansFrameSubmitOrchestrator secondSlot;
	firstSlot.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),
		reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	secondSlot.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),
		reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	const auto addFrame = [](VansFrameSubmitOrchestrator& slotGraph, uintptr_t handle)
	{
		VansFrameSubmitNode frame;
		frame.name = "GraphicsFrame";
		frame.commandBuffers = { reinterpret_cast<VkCommandBuffer>(handle) };
		frame.fence = reinterpret_cast<VkFence>(handle + 2);
		slotGraph.AddNode(std::move(frame));
	};
	addFrame(firstSlot, 10);
	addFrame(secondSlot, 20);
	const bool bothPending = firstSlot.Execute() && secondSlot.Execute() &&
		firstSlot.HasPendingWork() && secondSlot.HasPendingWork() &&
		calls.submit == 2 && calls.wait == 0;
	const bool independentRetirement = firstSlot.WaitForCompletion() &&
		!firstSlot.HasPendingWork() && secondSlot.HasPendingWork() &&
		secondSlot.WaitForCompletion() && !secondSlot.HasPendingWork() &&
		calls.wait == 2;
	firstSlot.Shutdown();
	secondSlot.Shutdown();

	// The binary acquire/present semaphores occupy entries in the timeline
	// value arrays; Vulkan ignores their zero values but requires matching counts.
	calls = {};
	VansFrameSubmitOrchestrator timelineGraph;
	timelineGraph.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),
		reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	VansFrameSubmitNode timelineFrame;
	timelineFrame.name = "TimelineFrame";
	timelineFrame.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(30)) };
	timelineFrame.externalWaits = {
		{ reinterpret_cast<VkSemaphore>(uintptr_t(31)), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0 },
		{ reinterpret_cast<VkSemaphore>(uintptr_t(32)), VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 17, true }
	};
	timelineFrame.externalSignals = {
		{ reinterpret_cast<VkSemaphore>(uintptr_t(33)), 0 },
		{ reinterpret_cast<VkSemaphore>(uintptr_t(34)), 18, true }
	};
	timelineFrame.fence = reinterpret_cast<VkFence>(uintptr_t(35));
	timelineGraph.AddNode(std::move(timelineFrame));
	const bool mixedSemaphoreContract = timelineGraph.Execute() &&
		calls.timelineSubmits == 1 && calls.timelinePayloadValid &&
		timelineGraph.WaitForCompletion();
	timelineGraph.Shutdown();

	// Two slot graphs share the actual queue's timeline counter. Only a
	// successfully submitted node publishes its completion value.
	calls = {};
	VansQueueTimelines queueTimelines;
	const VkDevice fakeDevice = reinterpret_cast<VkDevice>(uintptr_t(1));
	const VkQueue fakeQueue = reinterpret_cast<VkQueue>(uintptr_t(2));
	const bool timelineReady = queueTimelines.Initialize(fakeDevice, fakeQueue, fakeQueue) &&
		calls.timelineCreated == 1 && calls.created == 1 &&
		queueTimelines.NextSignal(fakeQueue).value == 1;
	VansFrameSubmitOrchestrator timelineSlot0;
	VansFrameSubmitOrchestrator timelineSlot1;
	timelineSlot0.Bind(fakeDevice, fakeQueue, fakeQueue);
	timelineSlot1.Bind(fakeDevice, fakeQueue, fakeQueue);
	timelineSlot0.SetQueueTimelines(&queueTimelines);
	timelineSlot1.SetQueueTimelines(&queueTimelines);
	addFrame(timelineSlot0, 40);
	addFrame(timelineSlot1, 50);
	const bool timelineSlotsSubmitted = timelineReady && timelineSlot0.Execute() &&
		timelineSlot1.Execute() && timelineSlot0.HasPendingWork() &&
		timelineSlot1.HasPendingWork() && calls.timelineSubmits == 2 &&
		calls.timelinePayloadValid;
	const auto firstPoint = timelineSlot0.GetSubmittedTimelinePoint("GraphicsFrame");
	const auto secondPoint = timelineSlot1.GetSubmittedTimelinePoint("GraphicsFrame");
	const bool timelineOrder = firstPoint && secondPoint &&
		firstPoint->semaphore == secondPoint->semaphore &&
		firstPoint->value == 1 && secondPoint->value == 2 &&
		queueTimelines.NextSignal(fakeQueue).value == 3;
	const bool timelineSlotsRetired = timelineSlot0.WaitForCompletion() &&
		timelineSlot1.WaitForCompletion();
	timelineSlot0.Reset();
	VansFrameSubmitNode partialFirst;
	partialFirst.name = "PartialFirst";
	partialFirst.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(60)) };
	timelineSlot0.AddNode(std::move(partialFirst));
	VansFrameSubmitNode partialLast;
	partialLast.name = "PartialLast";
	partialLast.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(61)) };
	partialLast.fence = reinterpret_cast<VkFence>(uintptr_t(62));
	timelineSlot0.AddNode(std::move(partialLast));
	calls.failSubmit = calls.submit + 2;
	const bool partialTimelineRollback = !timelineSlot0.Execute() &&
		!timelineSlot0.HasPendingWork() && calls.idle == 1 &&
		timelineSlot0.GetSubmittedTimelinePoint("PartialFirst").has_value() &&
		timelineSlot0.GetSubmittedTimelinePoint("PartialFirst")->value == 3 &&
		!timelineSlot0.GetSubmittedTimelinePoint("PartialLast") &&
		queueTimelines.NextSignal(fakeQueue).value == 4;
	timelineSlot0.Reset();
	addFrame(timelineSlot0, 70);
	const bool recoveredTimelineSubmit = timelineSlot0.Execute() &&
		timelineSlot0.GetSubmittedTimelinePoint("GraphicsFrame").has_value() &&
		timelineSlot0.GetSubmittedTimelinePoint("GraphicsFrame")->value == 4 &&
		timelineSlot0.WaitForCompletion();
	timelineSlot0.Shutdown();
	timelineSlot1.Shutdown();
	queueTimelines.Shutdown();
	const bool aliasedTimelineDestroyedOnce = calls.destroyed == 1;
	calls = {};
	VansQueueTimelines distinctQueueTimelines;
	const VkQueue otherQueue = reinterpret_cast<VkQueue>(uintptr_t(3));
	const bool distinctQueuesHaveDistinctTimelines =
		distinctQueueTimelines.Initialize(fakeDevice, fakeQueue, otherQueue) &&
		calls.timelineCreated == 2 &&
		distinctQueueTimelines.NextSignal(fakeQueue).semaphore !=
			distinctQueueTimelines.NextSignal(otherQueue).semaphore;
	distinctQueueTimelines.Shutdown();
	// Recreate the first three PT submissions across a successful idle drain.
	// The old graph relied solely on physical resource records that were cleared.
	for (bool ordered : { false, true })
	{
		calls = {};
		VansQueueTimelines signals;
		VansCrossFrameResourceLedger history;
		VansFrameSubmitOrchestrator handoff;
		handoff.Bind(fakeDevice, fakeQueue, fakeQueue);
		if (!signals.Initialize(fakeDevice, fakeQueue, fakeQueue)) return false;
		handoff.SetQueueTimelines(&signals);
		handoff.SetCrossFrameResourceLedger(&history);
		for (uintptr_t i = 1; i <= 3; ++i)
		{
			handoff.Reset();
			VansFrameSubmitNode next;
			next.name = "GraphicsFrame";
			next.commandBuffers = { reinterpret_cast<VkCommandBuffer>(120 + i) };
			next.fence = reinterpret_cast<VkFence>(130 + i);
			next.waitForPreviousQueueSubmission = ordered;
			const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
			next.resources = { { "SharedGrass", stages, VK_ACCESS_SHADER_WRITE_BIT,
				VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
				VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(144))) } };
			handoff.AddNode(std::move(next));
			if (!handoff.Execute() || !handoff.WaitForCompletion()) return false;
			const bool needsWait = i == 3 || (i == 2 && ordered);
			if (calls.partWaits.back() != (needsWait ? 1u : 0u) || !calls.timelinePayloadValid) return false;
			if (needsWait && (calls.crossFrameWaitSemaphore != signals.NextSignal(fakeQueue).semaphore ||
				calls.crossFrameWaitValue != i - 1 ||
				calls.crossFrameWaitStages != ((i == 3 ? stages : 0u) | (ordered ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : 0u)))) return false;
			if (i == 1) history.Clear();
		}
		handoff.Shutdown();
		signals.Shutdown();
	}
	// Use the production PT geometry declarations all the way to fake vkQueueSubmit.
	// Both slots remain in flight. Isolate resource-ledger coverage from the queue fallback.
	for (unsigned variant = 0; variant < 5; ++variant)
	{
		calls = {};
		VansQueueTimelines signals;
		VansCrossFrameResourceLedger history;
		VansPathFrameGeometry geometry;
		geometry.Prepare(true, true);
		VansFrameSubmitOrchestrator graphs[2];
		if (!signals.Initialize(fakeDevice, fakeQueue, fakeQueue)) return false;
		const auto shared = reinterpret_cast<VkBuffer>(uintptr_t(145));
		for (unsigned slot = 0; slot < 2; ++slot)
		{
			auto& graph = graphs[slot];
			graph.Bind(fakeDevice, fakeQueue, fakeQueue);
			graph.SetQueueTimelines(&signals);
			graph.SetCrossFrameResourceLedger(&history);
			VansFrameSubmitNode node;
			node.name = "GraphicsFrame";
			node.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(150 + slot)) };
			node.fence = reinterpret_cast<VkFence>(uintptr_t(160 + slot));
			node.waitForPreviousQueueSubmission = variant == 1;
			if (variant == 2)
			{
				if (!slot) node.resources.push_back({ "MeshUpload", VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
					VansPhysicalResourceIdentity::ForBuffer(shared) });
				else geometry.AppendIndices(node, 0, shared, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, true);
			}
			else
			{
				geometry.AppendBlas(node, "PathTracingTerrainAS", shared, slot, !slot);
				if (slot && variant == 3) node.resources.back().stages &= ~VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
				if (slot && variant == 4) node.resources.clear();
			}
			graph.AddNode(std::move(node));
			if (!graph.Execute()) return false;
			geometry.Accept(slot);
		}
		const auto stages = calls.crossFrameWaitStages;
		const bool asWait = (stages & VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR) != 0;
		if (!graphs[0].HasPendingWork() || !graphs[1].HasPendingWork() || calls.wait ||
			calls.partWaits.size() != 2 || calls.partWaits[0] || calls.partWaits[1] != (variant == 4 ? 0u : 1u) ||
			asWait != (variant < 3) || !calls.timelinePayloadValid ||
			(variant != 4 && (calls.crossFrameWaitValue != 1 ||
				calls.crossFrameWaitSemaphore != signals.NextSignal(fakeQueue).semaphore)) ||
			(variant == 1 && !(stages & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT))) return false;
		if (!graphs[0].WaitForCompletion() || !graphs[1].HasPendingWork() || !graphs[1].WaitForCompletion()) return false;
		for (auto& graph : graphs) graph.Shutdown();
		signals.Shutdown();
	}

    // Keep the queue timeline across the maintenance drain. Ring order is
    // 0 -> 1 -> 0 here. The second and third submissions must overlap on CPU.
    for (bool ordered : {false,true})
    {
        calls = {};
        VansQueueTimelines timeline;
        VansCrossFrameResourceLedger ledger;
        VansFrameSubmitOrchestrator ring[2];
        VansPathFrameGeometry geometry;
        if (!timeline.Initialize(fakeDevice,fakeQueue,fakeQueue)) return false;
        for (auto& graph : ring)
        {
            graph.Bind(fakeDevice,fakeQueue,fakeQueue);
            graph.SetQueueTimelines(&timeline);
            graph.SetCrossFrameResourceLedger(&ledger);
        }
        const auto terrain = reinterpret_cast<VkBuffer>(uintptr_t(182));
        const auto bank = [](unsigned slot) { return reinterpret_cast<VkBuffer>(uintptr_t(183 + slot)); };
        for (unsigned signal = 1; signal <= 3; ++signal)
        {
            unsigned slot = (signal - 1) % 2;
            auto& graph = ring[slot];
            graph.Reset();
            VansFrameSubmitNode node;
            node.name = "GraphicsFrame";
            const auto cmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(185 + slot));
            node.commandBuffers = {cmd};
            node.fence = reinterpret_cast<VkFence>(uintptr_t(187 + slot));
            node.waitForPreviousQueueSubmission = ordered;
            geometry.Prepare(true,true);
            geometry.AppendBlas(node,"PathTracingTerrainAS",terrain,slot,signal != 3);
            geometry.AppendBlas(node,"PathTracingDynamicAS/0",bank(slot),slot,true);
            VansPathFrameGeometry::AppendIndices(node,0,reinterpret_cast<VkBuffer>(uintptr_t(189)),
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,true);
            graph.AddNode(std::move(node));
            if (!graph.Execute() || !graph.HasPendingWork() || calls.parts.back().front()!=cmd ||
                !calls.timelinePayloadValid || timeline.NextSignal(fakeQueue).value!=signal+1) return false;
            geometry.Accept(slot);
            const bool wait = signal == 3 || (ordered && signal == 2);
            const auto required = (ordered ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : 0u) |
                (signal == 3 ? VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0u);
            if (calls.partWaits.back() != unsigned(wait) || (wait &&
                (calls.crossFrameWaitValue != signal-1 || calls.crossFrameWaitStages != required ||
                 calls.crossFrameWaitSemaphore != timeline.NextSignal(fakeQueue).semaphore))) return false;
            if (signal==1)
            {
                if (!graph.WaitForCompletion() || VansGraphics::vkDeviceWaitIdle(fakeDevice)!=VK_SUCCESS) return false;
                ledger.Clear();
            }
        }
        if (calls.wait!=1 || calls.idle!=1 || calls.pendingFences.size()!=2 || calls.invalidFenceReuse ||
            !ring[1].HasPendingWork() || !ring[0].HasPendingWork() ||
            !ring[1].WaitForCompletion() || !ring[0].HasPendingWork() || !ring[0].WaitForCompletion()) return false;
        for (auto& graph : ring) graph.Shutdown();
        timeline.Shutdown();
    }
    {
        struct Guide
        {
            VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
            Guide& GetImage() { return *this; }
            VkImageLayout GetImageLayout() const { return layout; }
            void SetTrackedImageLayout(VkImageLayout next) { layout = next; }
        } data[4];
        Guide* guides[] = {&data[0], &data[1], &data[2], &data[3]};
        VansPathGuideLayouts layouts;
        for (bool queued : {false,true,false})
        {
            const auto old = data[0].layout;
            layouts.Begin(guides);
            for (auto& guide : data) guide.layout = queued || old == VK_IMAGE_LAYOUT_GENERAL ?
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
            layouts.Resolve(guides,queued);
            for (const auto& guide : data)
                if (guide.layout != (queued ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : old)) return false;
        }
    }
    {
        VansTexture slots[8];
        for (const auto& entry : std::array<std::pair<unsigned,unsigned>,8>{{
            {0u,1u},{PT_GRASS,9u},{PT_TREE|PT_LEAF,17u},{PT_GLASS,63u},
            {PT_CLOTH,5u},{PT_HAIR,5u},{PT_UNLIT,1u},{PT_ALPHA,17u}}})
        {
            VansVKBindlessTextureTable linked;
            linked.Reset({slots,slots+1,slots+2,slots+3,slots+4,slots+5,slots+6,slots+7});
            VansPathFrameGeometry::TrackMipSignals(linked,{0,0,entry.first|(1u<<PT_TEXTURE_SHIFT),
                entry.first==PT_ALPHA || entry.first==PT_UNLIT || entry.first==PT_GRASS ? 1u : 0u});
            for (unsigned k=0;k<8;++k)
            {
                const auto before = linked.ContentRevision();
                linked.MarkImageChanged(slots[k],false);
                if (linked.ContentRevision()!=before+((entry.second<<1u)>>k & 1u)) return false;
            }
        }
        std::cout << "PT_MIP_SIGNALS cases=64 albedo=1 grassTransmission=1 leafMask=1 unused=0\n";
        VansTexture emitter, mask, unrelated;
        VansVKBindlessTextureTable table;
        table.Reset({&emitter,&unrelated,&mask,&emitter});
        table.TrackMipSignal(3);
        table.TrackMipSignal(2);
        const auto start = table.ContentRevision();
        table.MarkImageChanged(unrelated,false);
        if (table.ContentRevision()!=start) return false;
        table.MarkImageChanged(emitter,false);
        if (table.ContentRevision()!=start+1) return false;
        table.MarkImageChanged(mask,false);
        if (table.ContentRevision()!=start+2) return false;
        table.MarkImageChanged(unrelated,true);
        if (table.ContentRevision()!=start+3) return false;
        std::cout << "PT_SIGNAL unrelated=0 aliasEmitter=1 mask=1 sourceChanged=1\n";
    }
    {
        // Exercise the actual workset producer at the five archived pool capacities.
        // Saturate every page. No assumptions about culling or the historical page split.
        unsigned total = 0;
        for (unsigned capacity : {1280u,1152u,768u,1408u,3328u})
        {
            const auto groups = BuildGrassWorkgroups(capacity,{{64,capacity-64,capacity-64},{0,64,64}});
            unsigned covered = 0;
            for (const auto& group : groups)
                for (unsigned i=0;i<GrassWorkgroupWidth;++i)
                {
                    const auto local = group.localBase+i;
                    if (local >= group.instanceCount) continue;
                    if (group.baseInstance+local >= capacity || ++covered > capacity) return false;
                }
            if (covered!=capacity) return false;
            total += unsigned(groups.size());
            try { BuildGrassWorkgroups(capacity,{{0,capacity,capacity},{0,64,64}}); return false; }
            catch (const std::invalid_argument&) {}
            try { BuildGrassWorkgroups(capacity,{{64,capacity,capacity}}); return false; }
            catch (const std::invalid_argument&) {}
        }
        if (total != 124) return false;
        std::cout << "PT_WORKSET saturated=7936 groups=" << total << " invalidRejected=10\n";
    }
	// A later compute write to the same physical image must wait for the
	// previous frame's graphics read while both frame graphs remain pending.
	calls = {};
	VansQueueTimelines resourceTimelines;
	VansCrossFrameResourceLedger resourceLedger;
	VansFrameSubmitOrchestrator readerGraph;
	VansFrameSubmitOrchestrator writerGraph;
	readerGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	writerGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	const bool resourceTimelinesReady = resourceTimelines.Initialize(fakeDevice, fakeQueue, otherQueue);
	readerGraph.SetQueueTimelines(&resourceTimelines);
	writerGraph.SetQueueTimelines(&resourceTimelines);
	readerGraph.SetCrossFrameResourceLedger(&resourceLedger);
	writerGraph.SetCrossFrameResourceLedger(&resourceLedger);
	const auto imageIdentity = VansPhysicalResourceIdentity::ForImage(
		reinterpret_cast<VkImage>(uintptr_t(80)));
	VansFrameSubmitNode reader;
	reader.name = "PreviousGraphicsRead";
	reader.queue = VansQueueRole::Graphics;
	reader.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(81)) };
	reader.resources = { { "CloudShadow", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
		imageIdentity } };
	reader.fence = reinterpret_cast<VkFence>(uintptr_t(82));
	readerGraph.AddNode(std::move(reader));
	VansFrameSubmitNode writer;
	writer.name = "NextComputeWrite";
	writer.queue = VansQueueRole::Compute;
	writer.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(83)) };
	writer.resources = { { "CloudShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
		imageIdentity } };
    auto alias = writer.resources.front();
    alias.name = "CloudShadowAlias";
    alias.stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
    alias.access = VK_ACCESS_TRANSFER_WRITE_BIT;
    writer.resources.push_back(alias);
	writer.fence = reinterpret_cast<VkFence>(uintptr_t(84));
	writerGraph.AddNode(std::move(writer));
    // A distinctive reader value catches accidental use of the current writer point.
    for (std::uint64_t value = 1; value <= 37; ++value)
        resourceTimelines.CommitSignal(fakeQueue, value);
	const bool physicalResourceWait = resourceTimelinesReady && readerGraph.Execute() &&
		writerGraph.Execute() && readerGraph.HasPendingWork() &&
		writerGraph.HasPendingWork() && calls.wait == 0 &&
		calls.crossFrameWaits == 1 &&
		readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead") &&
		calls.crossFrameWaitSemaphore ==
			readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead")->semaphore &&
		calls.crossFrameWaitValue ==
			readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead")->value &&
		calls.crossFrameWaitStages == (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT) &&
		calls.timelinePayloadValid && resourceLedger.ResourceCount() == 1;
    const auto waitsBeforeAudit = calls.wait;
    const auto submitsBeforeAudit = calls.submit;
    const auto readerBeforeAudit = readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead");
    const auto ledgerCountBeforeAudit = resourceLedger.ResourceCount();
    const auto readerAudit = readerGraph.BuildCrossFrameWaitSummary();
    const auto writerAudit = writerGraph.BuildCrossFrameWaitSummary();
    const bool physicalWaitAudit = physicalResourceWait &&
        readerAudit.find("Node name=\"PreviousGraphicsRead\"") != std::string::npos &&
        readerAudit.find("ResourceWait resource=") == std::string::npos &&
        writerAudit.find("Node name=\"NextComputeWrite\"") != std::string::npos &&
        writerAudit.find("ResourceWait resource=\"CloudShadow\"") != std::string::npos &&
        writerAudit.find("ResourceWaitCombined semaphore=") != std::string::npos &&
        writerAudit.find("ResourceWaitCombined semaphore=") == writerAudit.rfind("ResourceWaitCombined semaphore=") &&
        writerAudit.find("ResourceWait resource=\"CloudShadowAlias\"") != std::string::npos &&
        writerAudit.find(" value=38 stages=0x1800") != std::string::npos &&
        writerAudit.find("value=" + std::to_string(readerBeforeAudit->value)) != std::string::npos &&
        calls.wait == waitsBeforeAudit && calls.submit == submitsBeforeAudit &&
        resourceLedger.ResourceCount() == ledgerCountBeforeAudit &&
        readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead")->value == readerBeforeAudit->value;
	const bool physicalGraphsRetired = readerGraph.WaitForCompletion() &&
		writerGraph.WaitForCompletion();
	readerGraph.Reset();
	writerGraph.Reset();
	const auto secondImageIdentity = VansPhysicalResourceIdentity::ForImage(
		reinterpret_cast<VkImage>(uintptr_t(85)));
	VansFrameSubmitNode computeReader;
	computeReader.name = "PreviousComputeRead";
	computeReader.queue = VansQueueRole::Compute;
	computeReader.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(86)) };
	computeReader.resources = { { "CascadeShadowMap", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
		true, false, true, false, secondImageIdentity } };
	computeReader.fence = reinterpret_cast<VkFence>(uintptr_t(87));
	readerGraph.AddNode(std::move(computeReader));
	VansFrameSubmitNode graphicsWriter;
	graphicsWriter.name = "NextGraphicsWrite";
	graphicsWriter.queue = VansQueueRole::Graphics;
	graphicsWriter.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(88)) };
	graphicsWriter.resources = { { "CascadeShadowMap", VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
		true, true, true, false, secondImageIdentity } };
	graphicsWriter.fence = reinterpret_cast<VkFence>(uintptr_t(89));
	writerGraph.AddNode(std::move(graphicsWriter));
	const bool reverseResourceWait = physicalGraphsRetired && readerGraph.Execute() &&
		writerGraph.Execute() && readerGraph.HasPendingWork() &&
		writerGraph.HasPendingWork() && calls.wait == 2 &&
		calls.crossFrameWaits == 2 &&
		readerGraph.GetSubmittedTimelinePoint("PreviousComputeRead") &&
		calls.crossFrameWaitSemaphore ==
			readerGraph.GetSubmittedTimelinePoint("PreviousComputeRead")->semaphore &&
		calls.crossFrameWaitValue ==
			readerGraph.GetSubmittedTimelinePoint("PreviousComputeRead")->value &&
		calls.crossFrameWaitStages == VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT &&
		calls.timelinePayloadValid && resourceLedger.ResourceCount() == 2;
	const bool reverseGraphsRetired = readerGraph.WaitForCompletion() &&
		writerGraph.WaitForCompletion();
	// 同队列相邻帧仍需内存依赖：提交顺序本身不发布 shader 写入。
	const VkSemaphore sameQueueTimeline = reinterpret_cast<VkSemaphore>(uintptr_t(90));
	VansCrossFrameResourceLedger sameQueueWriter;
	sameQueueWriter.PublishAccess(imageIdentity, true, fakeQueue, sameQueueTimeline, 5u);
	std::vector<VansCrossFrameResourceWait> sameQueueReadWaits;
	sameQueueWriter.CollectWaits(imageIdentity, false, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		sameQueueReadWaits);
	const bool sameQueueReadAfterWrite = sameQueueReadWaits.size() == 1u &&
		sameQueueReadWaits[0].semaphore == sameQueueTimeline &&
		sameQueueReadWaits[0].value == 5u &&
		sameQueueReadWaits[0].stages == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	VansCrossFrameResourceLedger sameQueueReader;
	sameQueueReader.PublishAccess(imageIdentity, false, fakeQueue, sameQueueTimeline, 6u);
	std::vector<VansCrossFrameResourceWait> sameQueueReadReadWaits;
	sameQueueReader.CollectWaits(imageIdentity, false, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		sameQueueReadReadWaits);
	const bool sameQueueReadAfterRead = sameQueueReadReadWaits.empty();
	std::vector<VansCrossFrameResourceWait> sameQueueWriteWaits;
	sameQueueReader.CollectWaits(imageIdentity, true, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		sameQueueWriteWaits);
	const bool sameQueueWriteAfterRead = sameQueueWriteWaits.size() == 1u &&
		sameQueueWriteWaits[0].semaphore == sameQueueTimeline &&
		sameQueueWriteWaits[0].value == 6u &&
		sameQueueWriteWaits[0].stages == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
	readerGraph.Shutdown();
	writerGraph.Shutdown();
	resourceTimelines.Shutdown();
	const bool resourceGraphsCleanedUp = calls.destroyed == 2;
	// A device-lost result from the second submit must survive the partial
	// submit drain and prevent this graph from submitting again.
	calls = {};
	VansQueueTimelines failureTimelines;
	const bool failureTimelinesReady = failureTimelines.Initialize(fakeDevice, fakeQueue, otherQueue);
	VansCrossFrameResourceLedger partialLedger, waitLedger, pollLedger;
	const auto shareLedger = [&](VansFrameSubmitOrchestrator& target, VansCrossFrameResourceLedger& ledger)
	{
		target.SetQueueTimelines(&failureTimelines);
		target.SetCrossFrameResourceLedger(&ledger);
	};
	VansFrameSubmitOrchestrator lostGraph;
	lostGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	shareLedger(lostGraph, partialLedger);
	VansFrameSubmitNode submittedBeforeLoss;
	submittedBeforeLoss.name = "SubmittedBeforeDeviceLoss";
	submittedBeforeLoss.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(100)) };
	submittedBeforeLoss.fence = reinterpret_cast<VkFence>(uintptr_t(101));
	lostGraph.AddNode(std::move(submittedBeforeLoss));
	VansFrameSubmitNode failedOnDeviceLoss;
	failedOnDeviceLoss.name = "DeviceLostSubmit";
	failedOnDeviceLoss.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(102)) };
	failedOnDeviceLoss.fence = reinterpret_cast<VkFence>(uintptr_t(103));
	lostGraph.AddNode(std::move(failedOnDeviceLoss));
	calls.failSubmit = 2;
	calls.failSubmitResult = VK_ERROR_DEVICE_LOST;
	const bool partialDeviceLossDetected = !lostGraph.Execute() &&
		lostGraph.WasDeviceLost() && !lostGraph.HasPendingWork() && calls.idle == 1;
	// The fake idle succeeds even after a failed queue submit. The failed
	// device cannot be made reusable by that success, including other slots.
	const bool noResetAfterLoss = !partialLedger.IsUsable() && calls.reset == 0;
	VansFrameSubmitOrchestrator otherSlot;
	otherSlot.Bind(fakeDevice, fakeQueue, otherQueue);
	shareLedger(otherSlot, partialLedger);
	addFrame(otherSlot, 112);
	std::string reason;
	const bool lostLedgerBlocksSibling = !otherSlot.Validate(&reason) &&
		reason.find("no usable queue timeline") != std::string::npos;
	otherSlot.Shutdown();
	const int submitsAtLoss = calls.submit;
	lostGraph.Reset();
	addFrame(lostGraph, 104);
	const bool lostGraphRejectsReuse = !lostGraph.Execute() && calls.submit == submitsAtLoss;
	lostGraph.Shutdown();
	calls = {};
	VansFrameSubmitOrchestrator firstLost;
	VansCrossFrameResourceLedger firstLedger;
	firstLost.Bind(fakeDevice, fakeQueue, otherQueue);
	shareLedger(firstLost, firstLedger);
	addFrame(firstLost, 114);
	calls.failSubmit = 1;
	calls.failSubmitResult = VK_ERROR_DEVICE_LOST;
	const bool firstInvalidated = !firstLost.Execute() && firstLost.WasDeviceLost() &&
		!firstLedger.IsUsable() && !firstLost.HasPendingWork() && !calls.idle && !calls.reset;
	firstLost.Shutdown();
	calls = {};
	VansFrameSubmitOrchestrator lostFenceGraph;
	lostFenceGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	shareLedger(lostFenceGraph, waitLedger);
	addFrame(lostFenceGraph, 106);
	const bool submittedBeforeFenceLoss = lostFenceGraph.Execute();
	calls.waitResult = VK_ERROR_DEVICE_LOST;
	const bool fenceDeviceLossDetected = submittedBeforeFenceLoss &&
		!lostFenceGraph.WaitForCompletion() && lostFenceGraph.WasDeviceLost();
	const bool waitInvalidated = !waitLedger.IsUsable() &&
		lostFenceGraph.GetLastError().find("vkWaitForFences result=-4 fences=1 submitted=1/1") != std::string::npos &&
		lostFenceGraph.GetLastError().find("GraphicsFrame queue=Graphics signal=") != std::string::npos;
	// A later successful wait must not turn a lost submission into valid feedback.
	calls.waitResult = VK_SUCCESS;
	const bool lossIsTerminal = !lostFenceGraph.WaitForSubmittedWork() &&
		!lostFenceGraph.WaitForCompletion() && lostFenceGraph.PollCompletion() == VK_ERROR_DEVICE_LOST &&
		lostFenceGraph.HasPendingWork() && calls.wait == 1;
	lostFenceGraph.Shutdown();
	const bool lossShutdown = !lostFenceGraph.HasPendingWork() && calls.wait == 1 && calls.idle == 0;
	// 第一帧发生设备错误时，第二帧仍有 pending fence。只做一次设备级等待，
	// 第二帧释放引用，不再尝试等待该 fence 或发布其反馈。
	calls = {};
	VansFrameSubmitOrchestrator sibling;
	sibling.Bind(fakeDevice, fakeQueue, otherQueue);
	addFrame(sibling, 107);
	const bool siblingSubmitted = sibling.Execute() && sibling.HasPendingWork();
	VansDeviceIdleState lostIdle;
	PFN_vkGetDeviceFaultInfoEXT readFault = [](VkDevice, VkDeviceFaultCountsEXT* counts, VkDeviceFaultInfoEXT* info) -> VkResult {
		if (!counts || !info || counts->vendorBinarySize || info->pVendorBinaryData ||
			!counts->addressInfoCount || !counts->vendorInfoCount) return VK_ERROR_UNKNOWN;
		counts->addressInfoCount = counts->vendorInfoCount = 1;
		info->pAddressInfos[0].reportedAddress = 0x123456789ull;
		info->pVendorInfos[0].vendorFaultCode = 33;
		return VK_INCOMPLETE;
	};
	const bool ignoreHealthy = ReadVulkanFaultOnce(fakeDevice,VK_SUCCESS,readFault).empty() && readFault;
	const auto report = ReadVulkanFaultOnce(fakeDevice,VK_ERROR_DEVICE_LOST,readFault);
	const bool faultOnce = ignoreHealthy && !readFault && report.find("partial=1")!=std::string::npos &&
		report.find("address=0x123456789")!=std::string::npos && report.find("code=33")!=std::string::npos &&
		ReadVulkanFaultOnce(fakeDevice,VK_ERROR_DEVICE_LOST,readFault).empty();
	std::cout << "DEVICE_FAULT_ONCE " << faultOnce << '\n';
	const auto idleFunction = VansGraphics::vkDeviceWaitIdle;
	VansGraphics::vkDeviceWaitIdle = [](VkDevice) -> VkResult { ++calls.idle; return VK_ERROR_DEVICE_LOST; };
	const bool idleReportedLoss = lostIdle.Wait(fakeDevice,false)==VK_ERROR_DEVICE_LOST;
	VansGraphics::vkDeviceWaitIdle = idleFunction;
	const bool idleIsTerminal = lostIdle.Wait(fakeDevice,true)==VK_ERROR_DEVICE_LOST &&
		lostIdle.DrainedAfterLoss(fakeDevice) && !lostIdle.DrainedAfterLoss(VK_NULL_HANDLE);
	sibling.Shutdown(&lostIdle);
	const bool lostIdleShutdown = siblingSubmitted && idleReportedLoss && idleIsTerminal &&
		!sibling.HasPendingWork() && calls.idle==1 && !calls.wait;
	calls = {};
	VansDeviceIdleState healthy;
	const bool idleRetry = healthy.Wait(fakeDevice,false)==VK_SUCCESS &&
		healthy.Wait(fakeDevice,false)==VK_SUCCESS && !healthy.DrainedAfterLoss(fakeDevice) && calls.idle==2;
	const bool lostBeforeIdle = healthy.Wait(fakeDevice,true)==VK_ERROR_DEVICE_LOST &&
		healthy.Wait(fakeDevice,true)==VK_ERROR_DEVICE_LOST && calls.idle==3;
	calls = {};
	VansFrameSubmitOrchestrator lostPollGraph;
	lostPollGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	shareLedger(lostPollGraph, pollLedger);
	addFrame(lostPollGraph, 108);
	VansGraphics::vkGetFenceStatus = [](VkDevice, VkFence) -> VkResult { return VK_NOT_READY; };
	const bool stillPending = lostPollGraph.Execute() && lostPollGraph.PollCompletion() == VK_NOT_READY &&
		pollLedger.IsUsable() && lostPollGraph.HasPendingWork() && lostPollGraph.GetLastError().empty();
	VansGraphics::vkGetFenceStatus = [](VkDevice, VkFence) -> VkResult { return VK_ERROR_DEVICE_LOST; };
	const bool pollLossDetected = stillPending &&
		lostPollGraph.PollCompletion() == VK_ERROR_DEVICE_LOST && lostPollGraph.WasDeviceLost();
	const bool pollInvalidated = !pollLedger.IsUsable() &&
		lostPollGraph.GetLastError().find("vkGetFenceStatus result=-4") != std::string::npos;
	VansGraphics::vkGetFenceStatus = [](VkDevice, VkFence) -> VkResult { return VK_SUCCESS; };
	const bool pollLossIsTerminal = lostPollGraph.PollCompletion() == VK_ERROR_DEVICE_LOST &&
		!lostPollGraph.WaitForCompletion() && lostPollGraph.HasPendingWork() && calls.wait == 0;
	lostPollGraph.Shutdown();
	failureTimelines.Shutdown();
	std::cout << "SUBMIT_LOSS noReset=" << noResetAfterLoss << " siblingBlocked=" << lostLedgerBlocksSibling
		<< " waitInvalidated=" << waitInvalidated << " pollInvalidated=" << pollInvalidated
		<< " firstInvalidated=" << firstInvalidated << " stillPending=" << stillPending << '\n';
	VansGraphics::vkGetFenceStatus = restore.status;
    calls={};
    VansFrameSubmitOrchestrator feedbackGraph;
    feedbackGraph.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),reinterpret_cast<VkQueue>(uintptr_t(2)),reinterpret_cast<VkQueue>(uintptr_t(3)));
    addFrame(feedbackGraph,208);
    const bool feedbackSubmitted=feedbackGraph.Execute();
    const bool feedbackWait=feedbackSubmitted && feedbackGraph.WaitForSubmittedWork() &&
        feedbackGraph.HasPendingWork() && calls.wait==1 && calls.reset==0 && calls.destroyed==0;
    const bool feedbackCannotReuse=!feedbackGraph.Execute() && feedbackGraph.HasPendingWork();
    const bool feedbackRetired=feedbackGraph.WaitForCompletion() && !feedbackGraph.HasPendingWork() && calls.wait==2;
    feedbackGraph.Shutdown();
    // 真实提交器的多段生命周期：前段无 host 等待、跨段语义依赖、最终统一退役。
    calls = {};
    VansQueueTimelines pipelineTimelines;
    const bool pipelineTimelineReady = pipelineTimelines.Initialize(fakeDevice, fakeQueue, otherQueue);
    VansFrameSubmitOrchestrator pipeline;
    pipeline.Bind(fakeDevice, fakeQueue, otherQueue);
    pipeline.SetQueueTimelines(&pipelineTimelines);
    VansCrossFrameResourceLedger pipelineLedger;
    pipeline.SetCrossFrameResourceLedger(&pipelineLedger);
    VansFrameSubmitNode first;
    first.name = "PipelineTrace"; first.queue = VansQueueRole::Compute;
    first.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(300))};
    first.fence = reinterpret_cast<VkFence>(uintptr_t(301));
    first.signals = {VansSyncPoint::GITraceReady};
    first.resources = {{"PipelineHit", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
        VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(309)))}};
    pipeline.AddNode(first);
    const bool firstPrefix = pipelineTimelineReady && pipeline.ExecuteRecordedPrefix() &&
        calls.submit == 1 && calls.wait == 0 && pipeline.HasPendingWork();
    const auto firstCompletion = pipeline.GetSubmittedTimelinePoint(first.name);
    const bool noPrefixReplay = !pipeline.ExecuteRecordedPrefix() && calls.submit == 1;
    VansFrameSubmitNode second;
    second.name = "PipelineGraphics"; second.queue = VansQueueRole::Graphics;
    second.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(302))};
    second.fence = reinterpret_cast<VkFence>(uintptr_t(303));
    second.waits = {{VansSyncPoint::GITraceReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT}};
    second.signals = {VansSyncPoint::DepthReady};
    second.resources = first.resources; second.resources[0].write = false;
    second.resources[0].stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    second.resources[0].access = VK_ACCESS_SHADER_READ_BIT;
    pipeline.AddNode(second);
    const bool secondPrefix = pipeline.ExecuteRecordedPrefix() && calls.submit == 2 && calls.wait == 0 &&
        firstCompletion && calls.crossFrameWaitSemaphore == firstCompletion->semaphore &&
        calls.crossFrameWaitValue == firstCompletion->value &&
        pipeline.GetSubmittedTimelinePoint(first.name)->value == firstCompletion->value;
    VansFrameSubmitNode tail;
    tail.name = "PipelineTail"; tail.queue = VansQueueRole::Compute;
    tail.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(304))};
    tail.fence = reinterpret_cast<VkFence>(uintptr_t(305));
    tail.waits = {{VansSyncPoint::DepthReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT}};
    tail.resources = first.resources;
    pipeline.AddNode(tail);
    const bool prefixOutcome=pipeline.ConsumeSubmittedWorkForOutcome() &&
        !pipeline.ConsumeSubmittedWorkForOutcome() && pipeline.HasSubmittedNodes();
    const bool finalizedPipeline = pipeline.Execute() && calls.submit == 3 && calls.wait == 0 &&
        calls.parts == std::vector<std::vector<VkCommandBuffer>>{first.commandBuffers, second.commandBuffers, tail.commandBuffers} &&
        calls.timelinePayloadValid && calls.invalidFenceReuse == 0 && calls.invalidFenceReset == 0;
    const bool tailOutcome=pipeline.ConsumeSubmittedWorkForOutcome() &&
        !pipeline.ConsumeSubmittedWorkForOutcome() && pipeline.HasPendingWork();
    VansFrameSubmitNode afterFinal = tail; afterFinal.name = "AfterFinal";
    pipeline.AddNode(afterFinal);
    const bool pipelineSealed = !pipeline.ContainsNode("AfterFinal") && !pipeline.Execute() && calls.submit == 3;
    const bool allPipelineFences = pipeline.WaitForSubmittedWork() && pipeline.HasPendingWork() && calls.wait == 1 &&
        calls.waitedFences == std::vector<VkFence>{first.fence, second.fence, tail.fence};
    const bool pipelineRetired = pipeline.WaitForCompletion() && !pipeline.HasPendingWork();
    pipeline.Shutdown();
    // 删除跨段真实资源的依赖时，不能用已发布 timeline 账本偷偷补成合法图。
    calls = {};
    VansFrameSubmitOrchestrator missingEdge;
    missingEdge.Bind(fakeDevice, fakeQueue, otherQueue); missingEdge.SetQueueTimelines(&pipelineTimelines);
    missingEdge.AddNode(first);
    const bool missingProducerSubmitted = missingEdge.ExecuteRecordedPrefix();
    auto noWait = second; noWait.waits.clear(); missingEdge.AddNode(noWait);
    const bool missingDependencyRejected = missingProducerSubmitted && !missingEdge.ExecuteRecordedPrefix() &&
        calls.submit == 1 && missingEdge.GetLastError().find("cross-queue resource hazard") != std::string::npos;
    missingEdge.Shutdown();
    // 第二段提交失败也必须退役第一段，并只发布真正成功的节点。
    calls = {};
    VansFrameSubmitOrchestrator failingPrefix;
    failingPrefix.Bind(fakeDevice, fakeQueue, otherQueue); failingPrefix.SetQueueTimelines(&pipelineTimelines);
    failingPrefix.AddNode(first);
    const bool beforeFailure = failingPrefix.ExecuteRecordedPrefix();
    const auto graphicsCounter = pipelineTimelines.NextSignal(fakeQueue).value;
    failingPrefix.AddNode(second); calls.failSubmit = calls.submit + 1;
    const bool pipelineFailureRetired = beforeFailure && !failingPrefix.ExecuteRecordedPrefix() &&
        !failingPrefix.HasPendingWork() && calls.idle == 1 && calls.pendingFences.empty() &&
        calls.invalidFenceReuse == 0 && calls.invalidFenceReset == 0 &&
        failingPrefix.GetSubmittedTimelinePoint(first.name) && !failingPrefix.GetSubmittedTimelinePoint(second.name) &&
        pipelineTimelines.NextSignal(fakeQueue).value == graphicsCounter;
    failingPrefix.Shutdown();
    // 已验证前缀必须继续约束新后缀；拒绝不能重放旧提交或丢掉旧 fence。
    const auto rejectsSuffix = [&](const std::function<void(VansFrameSubmitNode&)>& change,
        const char* expectedError) {
        calls = {};
        VansFrameSubmitOrchestrator graph;
        graph.Bind(fakeDevice, fakeQueue, otherQueue);graph.SetQueueTimelines(&pipelineTimelines);
        graph.AddNode(first);
        if(!graph.ExecuteRecordedPrefix())return false;
        auto consumer=second;change(consumer);graph.AddNode(std::move(consumer));
        const bool rejected=!graph.ExecuteRecordedPrefix() && calls.submit==1 && calls.wait==0 &&
            graph.HasPendingWork() && graph.GetLastError().find(expectedError)!=std::string::npos;
        // 失败的验证缓存也不能让第二次检查跳过同一错误。
        const bool repeatRejected=!graph.ExecuteRecordedPrefix() && calls.submit==1 &&
            graph.GetLastError().find(expectedError)!=std::string::npos;
        graph.Shutdown();
        return rejected && repeatRejected && calls.wait==1 && calls.invalidFenceReset==0;
    };
    const bool suffixContracts=
        rejectsSuffix([](auto& n){n.waits[0].stages=VK_PIPELINE_STAGE_TRANSFER_BIT;},"stage does not cover") &&
        rejectsSuffix([](auto& n){n.resources[0].physical=VansPhysicalResourceIdentity::ForBuffer(
            reinterpret_cast<VkBuffer>(uintptr_t(1310)));},"inconsistent physical resource identity") &&
        rejectsSuffix([&](auto& n){n.name=first.name;},"duplicate frame submit node name") &&
        rejectsSuffix([](auto& n){n.signals={VansSyncPoint::GITraceReady};},"multiple producers");
    // 多次追加和 vector 扩容后仍定位原资源声明，最终 fence 必须覆盖全部前段。
    calls = {};
    VansFrameSubmitOrchestrator growing;
    growing.Bind(fakeDevice,fakeQueue,otherQueue);growing.SetQueueTimelines(&pipelineTimelines);
    growing.AddNode(first);
    bool growingValid=growing.ExecuteRecordedPrefix();
    for(size_t i=0;i<40 && growingValid;++i)
    {
        auto reader=second;reader.name="Reader"+std::to_string(i);
        reader.commandBuffers={reinterpret_cast<VkCommandBuffer>(uintptr_t(1400+i))};
        reader.fence=reinterpret_cast<VkFence>(uintptr_t(1500+i));
        reader.signals=i==39?std::vector<VansSyncPoint>{VansSyncPoint::DepthReady}:std::vector<VansSyncPoint>{};
        growing.AddNode(std::move(reader));growingValid=growing.ExecuteRecordedPrefix();
    }
    growing.AddNode(tail);
    growingValid=growingValid && growing.Execute() && calls.submit==42 && calls.wait==0 &&
        growing.BuildDebugSummary().find("lastNode=PipelineTail")!=std::string::npos;
    growing.Shutdown();growingValid=growingValid && calls.wait==1 && calls.waitedFences.size()==42;
    // Validate 是只读审阅入口；后续合法 API 修改未提交资源后必须重新校验。
    calls = {};
    VansFrameSubmitOrchestrator reviewed;
    reviewed.Bind(fakeDevice,fakeQueue,otherQueue);reviewed.SetQueueTimelines(&pipelineTimelines);
    reviewed.AddNode(first);reviewed.AddNode(second);
    const bool reviewedValid=reviewed.Validate();
    auto inconsistent=second.resources;
    inconsistent[0].physical=VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(1600)));
    reviewed.AddQueueReadResources(VansQueueRole::Graphics,inconsistent);
    const bool reviewedMutationRejected=reviewedValid && !reviewed.Execute() && calls.submit==0 &&
        reviewed.GetLastError().find("inconsistent physical resource identity")!=std::string::npos;
    reviewed.Reset();reviewed.AddNode(first);reviewed.AddNode(second);
    const bool resetDropsOldValidation=reviewed.Validate();
    reviewed.Bind(fakeDevice,VK_NULL_HANDLE,otherQueue);
    const bool bindingInvalidates=resetDropsOldValidation && !reviewed.Validate() && calls.submit==0;
    reviewed.Shutdown();
    calls = {};
    VansFrameSubmitOrchestrator uncoveredSuffix;
    uncoveredSuffix.Bind(fakeDevice,fakeQueue,otherQueue);uncoveredSuffix.SetQueueTimelines(&pipelineTimelines);
    uncoveredSuffix.AddNode(first);
    const bool uncoveredPrefix=uncoveredSuffix.ExecuteRecordedPrefix();
    auto disconnected=second;disconnected.waits.clear();disconnected.resources.clear();
    uncoveredSuffix.AddNode(std::move(disconnected));
    const bool uncoveredTailRejected=uncoveredPrefix && !uncoveredSuffix.Execute() && calls.submit==1 &&
        uncoveredSuffix.GetLastError().find("not covered by the final completion fence")!=std::string::npos;
    uncoveredSuffix.Shutdown();pipelineTimelines.Shutdown();
    const bool incrementalValidation=suffixContracts && growingValid && reviewedMutationRejected &&
        resetDropsOldValidation && bindingInvalidates && uncoveredTailRejected;
    if(!incrementalValidation)std::cerr<<"INCREMENTAL_SUBMIT_VALIDATION_FAIL suffix="<<suffixContracts
        <<" growth="<<growingValid<<" mutation="<<reviewedMutationRejected<<" reset="<<resetDropsOldValidation
        <<" binding="<<bindingInvalidates<<" finalCoverage="<<uncoveredTailRejected<<'\n';
    else std::cout<<"INCREMENTAL_SUBMIT_VALIDATION_PASS suffixHazards=4 growingNodes=42 mutableReview=checked finalCoverage=checked\n";
    const bool pipelineContract = firstPrefix && noPrefixReplay && secondPrefix && prefixOutcome && finalizedPipeline && tailOutcome &&
        pipelineSealed && allPipelineFences && pipelineRetired && missingDependencyRejected && pipelineFailureRetired;
    // 超过 256 次反馈仍完整继续；批次 fence 退役前不得复用，后缀前不得 signal 消费者。
	return singleGraphContract && bothPending && independentRetirement &&
		mixedSemaphoreContract && timelineSlotsSubmitted && timelineOrder &&
		timelineSlotsRetired && partialTimelineRollback && recoveredTimelineSubmit &&
		aliasedTimelineDestroyedOnce && distinctQueuesHaveDistinctTimelines &&
		physicalResourceWait && physicalGraphsRetired && reverseResourceWait &&
		sameQueueReadAfterWrite && sameQueueReadAfterRead && sameQueueWriteAfterRead &&
		reverseGraphsRetired && resourceGraphsCleanedUp &&
		partialDeviceLossDetected && lostGraphRejectsReuse && fenceDeviceLossDetected &&
		failureTimelinesReady && firstInvalidated && noResetAfterLoss && lostLedgerBlocksSibling && waitInvalidated && pollInvalidated &&
		lossIsTerminal && lossShutdown && lostIdleShutdown && idleRetry && lostBeforeIdle && faultOnce && TestGraphicsCheckpoints() && TestVulkanFaultCapture(fakeDevice) &&
		pollLossDetected && pollLossIsTerminal &&
        feedbackWait && feedbackCannotReuse && feedbackRetired && pipelineContract && physicalWaitAudit && incrementalValidation;
}

bool TestAsyncComputeSubmitGraphContract()
{
	using namespace VansGraphics;
    {
        const auto workingLayout = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(901)), 0, 256};
        const auto samplingLayout = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(902)), 0, 256};
        const auto topology = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(908)), 0, 4096};
        const auto workingState = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(903)), 0, 480};
        const auto samplingState = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(904)), 0, 480};
        const auto previousState = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(905)), 0, 480};
        const auto build = [&](VansGIFrameAccess mode, VkPipelineStageFlags stages)
        {
            VansFrameSubmitNode node;
            VansGIFrameSubmission::AppendProbeLayoutAccess(node, mode, stages, workingLayout, samplingLayout,topology);
            VansGIFrameSubmission::AppendProbeStateAccess(node, mode, stages, "0", workingState, samplingState, previousState);
            return node;
        };
        const auto raster = build(VansGIFrameAccess::Sample, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        if (raster.resources.size() != 3 || std::any_of(raster.resources.begin(), raster.resources.end(),
            [&](const auto& r) { return r.write || (r.physical.buffer != samplingLayout.buffer && r.physical.buffer != samplingState.buffer && r.physical.buffer != topology.buffer); })) return false;
        VansCrossFrameResourceLedger ledger;
        for (const auto& r : raster.resources)
            ledger.PublishAccess(r.physical, r.write, reinterpret_cast<VkQueue>(uintptr_t(906)),
                reinterpret_cast<VkSemaphore>(uintptr_t(907)), 17);
        const auto trace = build(VansGIFrameAccess::Trace, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        std::vector<VansCrossFrameResourceWait> traceWaits, updateWaits;
        for (const auto& r : trace.resources) ledger.CollectWaits(r.physical, r.write, r.stages, traceWaits);
        if (!traceWaits.empty() || trace.resources.size() != 4) return false;
        const auto update = build(VansGIFrameAccess::ProbeUpdate, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        for (const auto& r : update.resources) ledger.CollectWaits(r.physical, r.write, r.stages, updateWaits);
        if (updateWaits.size() != 2 || std::any_of(updateWaits.begin(), updateWaits.end(),
            [](const auto& wait) {return wait.value != 17;})) return false;
        const auto receiver = build(VansGIFrameAccess::Receiver, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        if (receiver.resources.size() != 4 || std::any_of(receiver.resources.begin(), receiver.resources.end(),
            [&](const auto& r) {return r.physical.buffer == workingLayout.buffer || r.physical.buffer == workingState.buffer;})) return false;
    }

    {
        const auto command = reinterpret_cast<VkCommandBuffer>(uintptr_t(701));
        const auto fence = reinterpret_cast<VkFence>(uintptr_t(702));
        const auto image = reinterpret_cast<VkImage>(uintptr_t(703));
        VansSubmitResourceAccess video{"VideoTexture0", VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true, false, true, false, VansPhysicalResourceIdentity::ForImage(image)};
        const auto stable = VansGIFrameSubmission::BuildTrace(command, fence, {video}, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        if (!stable.waits.empty() || stable.name != VansGIFrameSubmission::TraceName ||
            stable.signals != std::vector<VansSyncPoint>{VansSyncPoint::GITraceReady}) return false;
        video.write = true;
        const auto streamed = VansGIFrameSubmission::BuildTrace(command, fence, {video}, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);
        constexpr VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
        if (streamed.waits.size() != 1u || streamed.waits[0].point != VansSyncPoint::DepthReady ||
            streamed.waits[0].stages != stages || streamed.resources.size() != 1u ||
            streamed.resources[0].write || streamed.resources[0].access != VK_ACCESS_SHADER_READ_BIT ||
            streamed.resources[0].stages != stages || streamed.resources[0].physical.image != image) return false;
        const auto update = VansGIFrameSubmission::BuildUpdate(command, fence);
        if (update.name != VansGIFrameSubmission::UpdateName || update.waits.size() != 2u ||
            update.waits[0].point != VansSyncPoint::GITraceReady ||
            update.waits[1].point != VansSyncPoint::ShadowMapsReady) return false;
        VansFrameSubmitOrchestrator uploadGraph;
        uploadGraph.Bind(reinterpret_cast<VkDevice>(uintptr_t(704)),
            reinterpret_cast<VkQueue>(uintptr_t(705)), reinterpret_cast<VkQueue>(uintptr_t(706)));
        VansFrameSubmitNode producer;
        producer.name = "GBuffer"; producer.queue = VansQueueRole::Graphics;
        producer.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(707))};
        producer.signals = {VansSyncPoint::DepthReady}; producer.resources = {video};
        VansFrameSubmitNode final;
        final.name = "Final"; final.queue = VansQueueRole::Graphics;
        final.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(708))};
        final.fence = reinterpret_cast<VkFence>(uintptr_t(709));
        final.waits = {{VansSyncPoint::GITraceReady, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT}};
        uploadGraph.AddNode(producer); uploadGraph.AddNode(streamed); uploadGraph.AddNode(final);
        std::string dependencyError;
        if (!uploadGraph.Validate(&dependencyError)) return false;
        uploadGraph.Reset();
        auto missingUploadWait = streamed; missingUploadWait.waits.clear();
        uploadGraph.AddNode(producer); uploadGraph.AddNode(std::move(missingUploadWait)); uploadGraph.AddNode(final);
        if (uploadGraph.Validate(&dependencyError) || dependencyError.find("cross-queue resource hazard") == std::string::npos)
            return false;
        uploadGraph.Reset();
        producer.resources[0].write = false;
        uploadGraph.AddNode(producer); uploadGraph.AddNode(stable); uploadGraph.AddNode(final);
        if (!uploadGraph.Validate(&dependencyError)) return false;
        uploadGraph.Shutdown();
    }
	std::vector<std::string> asyncCatalogErrors;
	if (!VansRenderPassCatalog::AuditAsyncMigrationContracts(asyncCatalogErrors))
		return false;

	VansQueueCapabilities capabilities;
	capabilities.graphicsFamily = 0u;
	capabilities.computeFamily = 0u;
	if (capabilities.SupportsAsyncCompute())
		return false;
	capabilities.computeFamily = 1u;
	capabilities.hasDedicatedAsyncComputeQueue = true;
	if (!capabilities.SupportsAsyncCompute())
		return false;

	Vans::VansProjectRenderSettingsData persistedSettings;
	persistedSettings.commandRecordingSettings.asyncComputeEnabled = true;
	persistedSettings.renderOutputSettings.width = 3840u;
	persistedSettings.renderOutputSettings.height = 2160u;
	const nlohmann::json encodedSettings =
		Vans::VansProjectSettingsJsonCodec::EncodeRenderSettings(persistedSettings);
	if (encodedSettings.value("schemaVersion", 0u) != 2u
		|| encodedSettings.contains("fsr")
		|| encodedSettings["upscaler"].value("backend", "") != "FSR"
		|| encodedSettings["upscaler"].value("quality", "") != "Quality"
		|| encodedSettings["outputResolution"].value("width", 0u) != 3840u
		|| encodedSettings["outputResolution"].value("height", 0u) != 2160u
		|| !encodedSettings.contains("cameraLensLimits")
		|| encodedSettings["cameraLensLimits"].value("minimumNearClip", 0.0f) != 0.1f
		|| !encodedSettings["commandRecording"].value("asyncComputeEnabled", false)
		|| encodedSettings["commandRecording"].value("framesInFlight", 0u) != 1u
		|| encodedSettings["commandRecording"].contains("frameContextRingEnabled")
		|| encodedSettings["commandRecording"].contains("asyncComputeMode")
		|| encodedSettings["commandRecording"].contains("asyncGIEnabled"))
	{
		return false;
	}
	Vans::VansProjectRenderSettingsData decodedSettings;
	std::vector<std::string> warnings;
	std::string codecError;
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		encodedSettings, decodedSettings, warnings, codecError))
	{
		return false;
	}
	if (!decodedSettings.commandRecordingSettings.asyncComputeEnabled
		|| decodedSettings.commandRecordingSettings.framesInFlight != 1u
		|| decodedSettings.renderOutputSettings.width != 3840u
		|| decodedSettings.renderOutputSettings.height != 2160u)
		return false;
	nlohmann::json twoFrameSettings = encodedSettings;
	twoFrameSettings["commandRecording"]["framesInFlight"] = 2u;
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		twoFrameSettings, decodedSettings, warnings, codecError)
		|| decodedSettings.commandRecordingSettings.framesInFlight != 2u)
		return false;
	for (const std::uint32_t invalidCount : { 0u, 3u })
	{
		nlohmann::json invalidFrameCount = encodedSettings;
		invalidFrameCount["commandRecording"]["framesInFlight"] = invalidCount;
		if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
			invalidFrameCount, decodedSettings, warnings, codecError)
			|| codecError != "commandRecording.framesInFlight must be 1 or 2")
			return false;
	}
	nlohmann::json obsoleteRingSettings = encodedSettings;
	obsoleteRingSettings["commandRecording"]["frameContextRingEnabled"] = true;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		obsoleteRingSettings, decodedSettings, warnings, codecError))
		return false;
	Vans::VansProjectSettings projectSettings;
	if (!projectSettings.SetCommandRecordingSettings(true, 2u, false)
		|| projectSettings.SetCommandRecordingSettings(false, 3u, true)
		|| projectSettings.GetCommandRecordingSettings().framesInFlight != 2u
		|| !projectSettings.GetCommandRecordingSettings().parallelEnabled)
		return false;

	nlohmann::json legacyWindowExtentSettings = encodedSettings;
	legacyWindowExtentSettings.erase("outputResolution");
	Vans::VansProjectRenderSettingsData decodedWindowExtentSettings;
	warnings.clear();
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		legacyWindowExtentSettings,
		decodedWindowExtentSettings,
		warnings,
		codecError)
		|| !decodedWindowExtentSettings.renderOutputSettings.UsesWindowExtent())
	{
		return false;
	}

	nlohmann::json invalidOutputSettings = encodedSettings;
	invalidOutputSettings["outputResolution"]["height"] = 0u;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		invalidOutputSettings,
		decodedWindowExtentSettings,
		warnings,
		codecError))
	{
		return false;
	}

	nlohmann::json legacySettings = encodedSettings;
	legacySettings["commandRecording"].erase("asyncComputeEnabled");
	legacySettings["commandRecording"]["asyncComputeMode"] = "Auto";
	Vans::VansProjectRenderSettingsData migratedSettings;
	warnings.clear();
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		legacySettings, migratedSettings, warnings, codecError)
		|| migratedSettings.commandRecordingSettings.asyncComputeEnabled
		|| !warnings.empty())
	{
		return false;
	}

	nlohmann::json schemaOneSettings = encodedSettings;
	schemaOneSettings["schemaVersion"] = 1;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		schemaOneSettings, migratedSettings, warnings, codecError))
	{
		return false;
	}
	nlohmann::json invalidUpscalerSettings = encodedSettings;
	invalidUpscalerSettings["upscaler"]["backend"] = "UnknownBackend";
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		invalidUpscalerSettings, migratedSettings, warnings, codecError))
	{
		return false;
	}
	nlohmann::json invalidCameraLensSettings = encodedSettings;
	invalidCameraLensSettings["cameraLensLimits"]["minimumNearClip"] = 0.0f;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		invalidCameraLensSettings, migratedSettings, warnings, codecError))
	{
		return false;
	}

	const VkDevice fakeDevice = reinterpret_cast<VkDevice>(uintptr_t(1));
	const VkQueue fakeGraphicsQueue = reinterpret_cast<VkQueue>(uintptr_t(2));
	const VkQueue fakeComputeQueue = reinterpret_cast<VkQueue>(uintptr_t(3));
	const VkCommandBuffer fakeComputeCmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(4));
	const VkCommandBuffer fakeGraphicsCmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(5));

	VansFrameSubmitOrchestrator graph;
	graph.Bind(fakeDevice, fakeGraphicsQueue, fakeComputeQueue);
	VansFrameSubmitNode producer;
	producer.name = "TileLight";
	producer.queue = VansQueueRole::Compute;
	producer.commandBuffers = { fakeComputeCmd };
	producer.signals = { VansSyncPoint::TileLightReady };
	producer.resources = {
		{ "TileLightLists", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false }
	};
	graph.AddNode(std::move(producer));

	VansFrameSubmitNode consumer;
	consumer.name = "Deferred";
	consumer.queue = VansQueueRole::Graphics;
	consumer.commandBuffers = { fakeGraphicsCmd };
	consumer.waits = {
		{ VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT }
	};
	consumer.resources = {
		{ "TileLightLists", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false }
	};
	consumer.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(consumer));
	std::string validationError;
	if (!graph.Validate(&validationError))
		return false;
	const std::string debugSummary = graph.BuildDebugSummary();
	if (debugSummary.find("TileLightReady") == std::string::npos
		|| debugSummary.find("TileLightLists") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	VansFrameSubmitNode shadowMaps;
	shadowMaps.name = "ShadowMaps";
	shadowMaps.queue = VansQueueRole::Graphics;
	shadowMaps.commandBuffers = { fakeGraphicsCmd };
	shadowMaps.signals = { VansSyncPoint::ShadowMapsReady };
	shadowMaps.resources = {
		{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false },
		{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false }
	};
	graph.AddNode(std::move(shadowMaps));

	VansFrameSubmitNode shadowConsumer;
	shadowConsumer.name = "DualPunctualShadowConsumer";
	shadowConsumer.queue = VansQueueRole::Compute;
	shadowConsumer.commandBuffers = { fakeComputeCmd };
	shadowConsumer.waits = {
		{ VansSyncPoint::ShadowMapsReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }
	};
	shadowConsumer.resources = {
		{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false },
		{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false }
	};
	shadowConsumer.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(shadowConsumer));
	if (!graph.Validate(&validationError))
		return false;
	const std::string dualShadowSummary = graph.BuildDebugSummary();
	if (dualShadowSummary.find("ShadowMapsReady") == std::string::npos
		|| dualShadowSummary.find("PunctualShadowAtlas0") == std::string::npos
		|| dualShadowSummary.find("PunctualShadowAtlas1") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	// Independent SSR and GI branches must join at the final graphics consumer.
	// In particular, the shared GBuffer predecessor does not order HZB -> SSR.
	const auto buildScreenBranches = [&](bool waitHZB, VkPipelineStageFlags hzbStages)
	{
		graph.Reset();
		VansFrameSubmitNode geometry;
		geometry.name = "ScreenGeometry";
		geometry.commandBuffers = { fakeGraphicsCmd };
		geometry.signals = { VansSyncPoint::GBufferMaterialReady };
		graph.AddNode(std::move(geometry));
		VansFrameSubmitNode hzb;
		hzb.name = "ScreenHZB";
		hzb.queue = VansQueueRole::Compute;
		hzb.commandBuffers = { fakeComputeCmd };
		hzb.waits = { { VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT } };
		hzb.signals = { VansSyncPoint::ScreenLightingReady };
		hzb.resources = { { "ScreenHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
			VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(101))) } };
		graph.AddNode(std::move(hzb));
		VansFrameSubmitNode ssr;
		ssr.name = "ScreenSSR";
		ssr.commandBuffers = { fakeGraphicsCmd };
		ssr.waits = { { VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT } };
		if (waitHZB) ssr.waits.push_back({ VansSyncPoint::ScreenLightingReady, hzbStages });
		ssr.signals = { VansSyncPoint::SSRReady };
		ssr.resources = {
			{ "ScreenHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(101))) },
			{ "ScreenColor", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(102))) },
			{ "ScreenSSRResult", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(103))) }
		};
		graph.AddNode(std::move(ssr));
		VansFrameSubmitNode gi;
		gi.name = "ScreenGI";
		gi.queue = VansQueueRole::Compute;
		gi.commandBuffers = { fakeComputeCmd };
		gi.signals = { VansSyncPoint::GIDataReady };
		gi.resources = { { "ScreenGIResult", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
			VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(104))) } };
		graph.AddNode(std::move(gi));
		VansFrameSubmitNode opaque;
		opaque.name = "ScreenOpaque";
		opaque.commandBuffers = { fakeGraphicsCmd };
		opaque.waits = {
			{ VansSyncPoint::SSRReady, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT },
			{ VansSyncPoint::GIDataReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT }
		};
		opaque.resources = {
			{ "ScreenSSRResult", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(103))) },
			{ "ScreenGIResult", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(104))) },
			{ "ScreenColor", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(102))) }
		};
		opaque.fence = reinterpret_cast<VkFence>(uintptr_t(6));
		graph.AddNode(std::move(opaque));
	};
	buildScreenBranches(true, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
	if (!graph.Validate(&validationError)) return false;
	const auto screenSummary = graph.BuildDebugSummary();
	if (screenSummary.find("ScreenLightingReady") == std::string::npos ||
		screenSummary.find("SSRReady") == std::string::npos) return false;
	buildScreenBranches(false, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
	if (graph.Validate(&validationError) ||
		validationError.find("cross-queue resource hazard") == std::string::npos) return false;
	buildScreenBranches(true, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	if (graph.Validate(&validationError) ||
		validationError.find("sync wait stage does not cover") == std::string::npos) return false;

	// Previous SceneColor must be visible to SSR, and its reader must complete
	// before a later slot overwrites it, including when both use the same queue.
	VansCrossFrameResourceLedger screenHistory;
	const auto colorIdentity = VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(102)));
	const auto historyQueue = reinterpret_cast<VkQueue>(uintptr_t(201));
	const auto historyTimeline = reinterpret_cast<VkSemaphore>(uintptr_t(202));
	screenHistory.PublishAccess(colorIdentity, true, historyQueue, historyTimeline, 10);
	std::vector<VansCrossFrameResourceWait> historyWaits;
	screenHistory.CollectWaits(colorIdentity, false, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, historyWaits);
	if (historyWaits.size() != 1 || historyWaits[0].semaphore != historyTimeline ||
		historyWaits[0].value != 10 || historyWaits[0].stages != VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) return false;
	screenHistory.PublishAccess(colorIdentity, false, historyQueue, historyTimeline, 11);
	historyWaits.clear();
	screenHistory.CollectWaits(colorIdentity, true, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, historyWaits);
	if (historyWaits.size() != 2 || historyWaits[0].value != 10 || historyWaits[1].value != 11 ||
		historyWaits[0].semaphore != historyTimeline || historyWaits[1].semaphore != historyTimeline ||
		historyWaits[0].stages != VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT ||
		historyWaits[1].stages != VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) return false;
	screenHistory.Clear();

	graph.Reset();
	VansFrameSubmitNode orphanCompute;
	orphanCompute.name = "OrphanCompute";
	orphanCompute.queue = VansQueueRole::Compute;
	orphanCompute.commandBuffers = { fakeComputeCmd };
	orphanCompute.signals = { VansSyncPoint::WaterWaveDone };
	graph.AddNode(std::move(orphanCompute));
	VansFrameSubmitNode uncoveredFinal;
	uncoveredFinal.name = "UncoveredFinal";
	uncoveredFinal.queue = VansQueueRole::Graphics;
	uncoveredFinal.commandBuffers = { fakeGraphicsCmd };
	uncoveredFinal.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(uncoveredFinal));
	if (graph.Validate(&validationError)
		|| validationError.find("not covered by the final completion fence") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	VansFrameSubmitNode unsafeProducer;
	unsafeProducer.name = "UnsafeProducer";
	unsafeProducer.queue = VansQueueRole::Compute;
	unsafeProducer.commandBuffers = { fakeComputeCmd };
	unsafeProducer.signals = { VansSyncPoint::TileLightReady };
	unsafeProducer.resources = {
		{ "SharedBuffer", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false }
	};
	graph.AddNode(std::move(unsafeProducer));
	VansFrameSubmitNode unsafeConsumer;
	unsafeConsumer.name = "UnsafeConsumer";
	unsafeConsumer.queue = VansQueueRole::Graphics;
	unsafeConsumer.commandBuffers = { fakeGraphicsCmd };
	unsafeConsumer.resources = {
		{ "SharedBuffer", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false }
	};
	unsafeConsumer.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(unsafeConsumer));
	if (graph.Validate(&validationError)
		|| validationError.find("cross-queue resource hazard") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	VansFrameSubmitNode invalidConsumer;
	invalidConsumer.name = "InvalidConsumer";
	invalidConsumer.queue = VansQueueRole::Graphics;
	invalidConsumer.commandBuffers = { fakeGraphicsCmd };
	invalidConsumer.waits = {
		{ VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT }
	};
	graph.AddNode(std::move(invalidConsumer));
	if (graph.Validate(&validationError))
		return false;

	graph.Shutdown();
	return true;
}

