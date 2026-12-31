#include "VansParticleSurfaceRenderer.h"
#include "../VansShaderManager.h"
#include "../TransparencyCore/VansTransparencyGPU.h"
#include "../../Util/VansLog.h"
#include <spirv_cross/spirv_cross.hpp>
#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
using Type=spirv_cross::SPIRType;
struct Signature
{
    // 同一张贴片使用同一组资源和顶点输出。自定义片元可以少用某些输入。
    // A packed capture SSBO has both record and word views. Compare the
    // exact multiset with the built-in pass, including each runtime stride.
    std::map<std::pair<uint32_t,uint32_t>,std::vector<std::vector<uint32_t>>> descriptors;
    std::map<uint32_t,std::vector<uint32_t>> inputs,outputs;
    bool parameterBlock=false;
};

Signature ReflectParticleFragment(const VansGraphicsShader& program)
{
    const auto& stages=program.m_ShaderModuleDataMap;
    if (stages.size()!=2 || !stages.count(VK_SHADER_STAGE_FRAGMENT_BIT) || !stages.count(VK_SHADER_STAGE_VERTEX_BIT))
        throw std::runtime_error("Expected vertex and fragment stages");
    const auto& bytes=stages.at(VK_SHADER_STAGE_FRAGMENT_BIT).m_ShaderSPIRVCode;
    if (bytes.empty() || bytes.size()%4) throw std::runtime_error("Missing particle fragment SPIR-V");
    std::vector<uint32_t> words(bytes.size()/4);
    std::memcpy(words.data(),bytes.data(),bytes.size());
    spirv_cross::Compiler module(std::move(words));
    const auto resources=module.get_shader_resources(module.get_active_interface_variables());
    if (!resources.subpass_inputs.empty() || !resources.separate_images.empty() || !resources.separate_samplers.empty() ||
        !resources.atomic_counters.empty() || !resources.acceleration_structures.empty())
        throw std::runtime_error("Unsupported particle shader resources");
    Signature signature;
    const auto add=[&](const auto& list, uint32_t kind) {
        for (const auto& resource : list)
        {
            const auto set=module.get_decoration(resource.id,spv::DecorationDescriptorSet);
            const auto binding=module.get_decoration(resource.id,spv::DecorationBinding);
            auto& views=signature.descriptors[{set,binding}];
            auto& entry=views.emplace_back();
            const auto& type=module.get_type(resource.type_id);
            entry.push_back(kind);
            if (kind<2)
            {
                const auto& base=module.get_type(resource.base_type_id);
                entry.push_back(static_cast<uint32_t>(module.get_declared_struct_size(base)));
                entry.push_back(static_cast<uint32_t>(base.member_types.size()));
                for (uint32_t i=0;i<base.member_types.size();++i)
                {
                    const auto& member=module.get_type(base.member_types[i]);
                    entry.insert(entry.end(),{module.type_struct_member_offset(base,i),uint32_t(member.basetype),
                        member.width,member.vecsize,member.columns,
                        member.array.empty() ? 0u : module.type_struct_member_array_stride(base,i)});
                }
            }
            else
            {
                const auto& image=type.image;
                entry.insert(entry.end(),{uint32_t(image.dim),uint32_t(image.arrayed),uint32_t(image.ms),
                    uint32_t(image.depth),uint32_t(image.format),uint32_t(module.get_type(image.type).basetype)});
            }
            for (auto size:type.array) entry.push_back(size);
        }
    };
    add(resources.uniform_buffers,0);
    add(resources.storage_buffers,1);
    add(resources.sampled_images,2);
    add(resources.storage_images,3);
    for (auto& [key,views]:signature.descriptors) std::sort(views.begin(),views.end());
    const auto interfaceValues=[&](const auto& list,auto& target) {
        for (const auto& resource : list)
        {
            const auto& type=module.get_type(resource.type_id);
            const auto location=module.get_decoration(resource.id,spv::DecorationLocation);
            if (!type.array.empty() || target.count(location)) throw std::runtime_error("Unexpected particle varying");
            target[location]={uint32_t(type.basetype),type.width,type.vecsize,type.columns,
                uint32_t(module.has_decoration(resource.id,spv::DecorationFlat))};
        }
    };
    interfaceValues(resources.stage_inputs,signature.inputs);
    interfaceValues(resources.stage_outputs,signature.outputs);
    if (resources.push_constant_buffers.size()==1)
    {
        const auto& block=module.get_type(resources.push_constant_buffers.front().base_type_id);
        if (block.member_types.size()==1)
        {
            const auto& array=module.get_type(block.member_types.front());
            signature.parameterBlock=module.type_struct_member_offset(block,0)==16 &&
                array.basetype==Type::Float && array.width==32 && array.vecsize==4 && array.columns==1 &&
                array.array.size()==1 && array.array.front()==4 && module.type_struct_member_array_stride(block,0)==16 &&
                module.get_declared_struct_size(block)==VANS_TRANSPARENCY_PARTICLE_DRAW_OFFSET;
        }
    }
    return signature;
}

void CheckParticleFragment(const VansGraphicsShader& shader,const VansGraphicsShader& reference,bool capture,const VansParticleProjectShader& author)
{
    auto expected=ReflectParticleFragment(reference);
    const auto program=ReflectParticleFragment(shader);
    // Extra project samplers use the color texture ABI. Only an explicitly
    // bound asset can satisfy a sampler that survived shader optimization.
    for (uint32_t slot:{1u,2u})
        if (program.descriptors.count({1u,slot}) && !(slot==1 ? author.detailGuid : author.maskGuid).empty())
            expected.descriptors[{1u,slot}]=expected.descriptors.at({1u,0u});
    if (!program.parameterBlock) throw std::runtime_error("Expected vec4[4] at push constant offset 16");
    if (program.outputs!=expected.outputs || !program.descriptors.count({1u,0u}))
        throw std::runtime_error("Expected particle color texture and matching pass outputs");
    for (const auto& [key,value] : program.descriptors)
    {
        const auto it=expected.descriptors.find(key);
        if (it==expected.descriptors.end() || it->second!=value)
            throw std::runtime_error("Incompatible descriptor set "+std::to_string(key.first)+
                " binding "+std::to_string(key.second)+(it==expected.descriptors.end() ? " (absent)" : " (type or layout)"));
    }
    for (const auto& [location,value] : program.inputs)
    {
        const auto it=expected.inputs.find(location);
        if (it==expected.inputs.end() || it->second!=value)
            throw std::runtime_error("Incompatible varying at location "+std::to_string(location));
    }
    if (capture && (program.descriptors!=expected.descriptors || program.inputs!=expected.inputs))
        throw std::runtime_error("Capture program must preserve particle history and transparency resources");
}
}

bool VansParticleSurfaceRenderer::BindProjectPrograms()
{
    const auto& registry=VansShaderManager::Get();
    if (!m_ProjectSlots || !m_Config.m_ProjectShader) return false;
    const auto& author=*m_Config.m_ProjectShader;
    const auto resolve=[&](const std::string& guid,uint32_t slot,VansGraphicsShader*& bound) {
        const bool capture=slot==1;
        const auto* entry=registry.FindProjectShaderEntry(guid, slot == 0 ? "ParticleForward" :
            slot == 1 ? "ParticleCapture" : "ParticlePT");
        auto* shader=entry ? registry.FindGraphicsShader(entry->name) : nullptr;
        if (!shader || !entry || entry->assetGuid!=guid) throw std::runtime_error("Missing graphics shader "+guid);
        if (bound==shader && m_ProjectHashes[slot]==shader->GetShaderBinaryHash()) return;
        const auto reference=capture ? "ParticleCapture" : "Particle";
        auto* builtin=registry.FindGraphicsShader(reference);
        if (!builtin || !registry.MatchesRegisteredVertexProgram(*shader,{reference}))
            throw std::runtime_error(entry->name+" must use the engine "+reference+" vertex stage");
        if (!entry->depthTest || entry->depthWrite || entry->depthCompareOp!=VK_COMPARE_OP_LESS_OR_EQUAL ||
            entry->cullMode!=VK_CULL_MODE_NONE || entry->primitiveTopology!=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
            entry->polygonMode!=VK_POLYGON_MODE_FILL || entry->enableAlphaBlend==capture ||
            entry->enableDecalBlend || entry->enablePremultipliedAlphaBlend || entry->enableAdditiveBlend ||
            (capture ? entry->colorAttachmentCount!=0 : entry->colorAttachmentCount>=0) ||
            entry->pushConstantSize!=(capture ? VANS_TRANSPARENCY_PARTICLE_PUSH_BYTES : VANS_TRANSPARENCY_PARTICLE_DRAW_OFFSET))
            throw std::runtime_error(entry->name+" has incompatible blend, depth, topology or push size");
        // PT 的高度雾 UBO 和光栅前景介质布局不同，必须对照真实 PT 模块验证。
        if (slot==2) m_ValidatedPTReference=0;
        else try { CheckParticleFragment(*shader,*builtin,capture,author); }
        catch (const std::exception& error) { throw std::runtime_error(entry->name+" "+error.what()); }
        bound=shader;
        m_ProjectHashes[slot]=shader->GetShaderBinaryHash();
    };
    try
    {
        resolve(author.forwardGuid,0,m_Shader);
        if (registry.FindGraphicsShader("ParticleCapture")) resolve(author.captureGuid,1,m_CaptureShader);
        if (!author.pathTracingGuid.empty()) resolve(author.pathTracingGuid,2,m_ProjectPT);
        return true;
    }
    catch (const std::exception& error)
    {
        VANS_LOG_ERROR("[Particle] ProjectGLSL output " << m_Config.m_NodeId << " " << error.what());
        return false;
    }
}

VansGraphicsShader* VansParticleSurfaceRenderer::ProjectPathTracingShader(const VansGraphicsShader& reference) const
{
    if (!m_ProjectPT) return nullptr;
    if (m_ValidatedPTReference!=0 && m_ValidatedPTReference==reference.GetShaderBinaryHash()) return m_ProjectPT;
    try
    {
        CheckParticleFragment(*m_ProjectPT,reference,false,*m_Config.m_ProjectShader);
        m_ValidatedPTReference=reference.GetShaderBinaryHash();
        return m_ProjectPT;
    }
    catch (const std::exception& error)
    {
        VANS_LOG_ERROR("[Particle] ProjectGLSL PT output " << m_Config.m_NodeId << " " << error.what());
        return nullptr;
    }
}
}
