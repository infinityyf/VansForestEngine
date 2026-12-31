#include "VansRenderDiagnostics.h"
#include "VansFrameDraws.h"
#include "VansScene.h"
#include "VansRenderFrame.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansShader.h"
#include "../RuntimeCore/VansFramePhase.h"
#include "VulkanCore/VansVKDevice.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "../AssetCore/VansShaderUsage.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../Util/VansLog.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace VansGraphics
{
namespace
{
bool Fail(std::string& error, const std::string& message) { error = message; return false; }
bool Affine(const glm::mat4& m)
{
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (!std::isfinite(m[i][j])) return false;
    const auto determinant = glm::determinant(glm::mat3(m));
    return std::isfinite(determinant) && determinant != 0 && m[0].w == 0 && m[1].w == 0 && m[2].w == 0 && m[3].w == 1;
}
VansRenderBounds Bounds(const VansMesh& mesh, const glm::mat4& m)
{
    return MakeRenderBoundsFromLocalAABB(mesh.GetLocalBoundsMin(), mesh.GetLocalBoundsMax(), m);
}
}
void VansFrameDraws::Begin()
{
    VANS_ASSERT_MAIN_THREAD();
    m_Closed = false;
    m_Requests.clear();
    m_Stats = {};
}

bool VansFrameDraws::Uses(const VansMaterial& material) const
{
    return std::any_of(m_Requests.begin(), m_Requests.end(), [&](const auto& r) { return r.material == &material; });
}

bool VansFrameDraws::Resolve(VansScene& scene, const VansDrawRequest& r, Request& request, std::string& error) const
{
    VANS_ASSERT_MAIN_THREAD();
    if (m_Closed) return Fail(error, "Draw frame is closed");
    if (r.world != &scene || r.sceneEpoch != scene.GetRenderSceneEpoch()) return Fail(error, "Draw submitted for another world or epoch");
    if (r.mode != VansDrawMode::Auto && r.mode != VansDrawMode::Single && r.mode != VansDrawMode::Instanced)
        return Fail(error, "Unknown draw mode");
    auto* model = static_cast<VansMesh*>(scene.FindMeshAsset(r.mesh));
    auto* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(r.material));
    if (!model || !material || !material->m_Config.definition) return Fail(error, "Missing model or shared material " + r.mesh + "/" + r.material);
    const auto index = r.submesh.value_or(0);
    if (!r.submesh && model->m_SubMeshes.size() > 1) return Fail(error, "Expected explicit submesh index");
    if (index >= std::max(size_t(1), model->m_SubMeshes.size())) return Fail(error, "Submesh index out of bounds");
    auto* mesh = model->m_SubMeshes.empty() ? model : model->m_SubMeshes[index];
    if (!mesh || !mesh->HasGpuGeometry() || !mesh->HasLocalBounds()) return Fail(error, "Mesh requires resident geometry and bounds");
    request.mesh = mesh;
    request.material = material;
    request.shadows = r.castShadows;
    request.stamp = material->HasPass(VansPass::SURFACE_STAMP);
    if (request.stamp)
    {
        const auto& passes = scene.ProjectRenderPasses();
        const auto& config = passes.Configuration();
        bool found = false;
        if (config) for (const auto& pass : config->passes)
        {
            if (pass.definition.usage != VansPass::SURFACE_STAMP) continue;
            found = true;
            bool enabled = false;
            if (passes.TryGetEnabled(pass.definition.passId, enabled) && enabled) return true;
        }
        return Fail(error, found ? "SurfaceStamp consumers disabled" : "No configured SurfaceStamp consumer");
    }
    const auto* entry = material->m_Config.definition->FindProgram(VansPass::GBUFFER);
    if (!entry || entry->instanceLayout != "MeshInstance" || !material->HasPass(VansPass::GBUFFER) ||
        material->GetGlobalMaterialIndex() < 0)
        return Fail(error, "Material has no enabled static mesh draw entry: " + r.material);
    return true;
}

bool VansFrameDraws::CanDraw(VansScene& scene, const VansDrawRequest& request, std::string& error) const
{
    Request resolved;
    return Resolve(scene, request, resolved, error);
}

bool VansFrameDraws::SubmitDraw(VansScene& scene, const VansDrawRequest& r, std::string& error)
{
    Request request;
    ++m_Stats.rejected;
    if (!Resolve(scene, r, request, error)) return false;
    const auto count = r.instances.size();
    if (!count || (r.mode != VansDrawMode::Instanced && count != 1)) return Fail(error, "Invalid instance count for draw mode");
    const auto* prior = m_Requests.empty() ? nullptr : &m_Requests.back();
    const bool merge = prior && r.mode == VansDrawMode::Auto && prior->automatic &&
        prior->material == request.material && prior->mesh == request.mesh && prior->shadows == r.castShadows;
    if (request.stamp)
    {
        const auto& passes = scene.ProjectRenderPasses();
        for (const auto& pass : passes.Configuration()->passes)
        {
            bool enabled = false;
            const auto& d = pass.definition;
            if (d.usage != VansPass::SURFACE_STAMP || !passes.TryGetEnabled(d.passId, enabled) || !enabled) continue;
            if (m_Stats.stampCount + count > d.maxElements || m_Stats.stampDraws + !merge > d.maxDraws ||
                (m_Stats.stampCount + count) * sizeof(VansStampInstanceGPU) > d.budgetBytes)
                return Fail(error, d.passId + ": stamp element, draw or byte budget exceeded");
        }
    }
    else if (m_Stats.instances + count > Capacity) return Fail(error, "Frame transform capacity exceeded");
    for (const auto& instance : r.instances)
    {
        if (!Affine(instance.transform) || (instance.previous && !Affine(*instance.previous)) ||
            !Bounds(*request.mesh, instance.transform).IsValid()) return Fail(error, "Invalid draw transform or bounds");
        if (request.stamp != instance.stamp.has_value()) return Fail(error, "Instance layout does not match material");
        if (const auto& stamp = instance.stamp)
        {
            if (instance.previous || !std::isfinite(stamp->depth) || !std::isfinite(stamp->phaseStart) ||
                !std::isfinite(stamp->phaseEnd) || !std::isfinite(stamp->load) || stamp->load < 0 || stamp->load > 2 ||
                (stamp->kind != VansStampInput::Kind::Foot && stamp->kind != VansStampInput::Kind::Tire))
                return Fail(error, "Invalid stamp depth, phase, kind or load");
        }
    }
    request.automatic = r.mode == VansDrawMode::Auto;
    request.group = merge ? prior->group : m_Stats.accepted + 1;
    request.instances = r.instances;
    if (request.stamp) { m_Stats.stampCount += unsigned(count); m_Stats.stampDraws += !merge; }
    else { m_Stats.instances += unsigned(count); m_Stats.draws += !merge; }
    m_Requests.push_back(std::move(request));
    --m_Stats.rejected;
    ++m_Stats.accepted;
    return true;
}

namespace
{
glm::vec4 Vector(const VansMaterial& material, const char* key)
{
    const auto* v = Vans::FindObjectField(material.m_Config.values.parameters, key);
    if (!v || (v->arrayItems.size() != 4 && v->arrayItems.size() != 3)) throw std::runtime_error(std::string("Missing validated stamp parameter ") + key);
    glm::vec4 out(0);
    for (unsigned i = 0; i < v->arrayItems.size(); ++i) out[i] = float(Vans::ReadSerializedNumber(v->arrayItems[i], 0));
    return out;
}

void CollectStamps(VansProjectRenderPassFrameInput& passes, VansMaterial& material, VansMesh& mesh,
    unsigned group, const std::vector<VansDrawElement>& elements)
{
    if (!passes.configuration) return;
    for (size_t i = 0; i < passes.passes.size(); ++i)
    {
        const auto& d = passes.configuration->passes[i].definition;
        auto& pass = passes.passes[i];
        if (d.usage != VansPass::SURFACE_STAMP || !pass.enabled || !pass.worldWindowValid) continue;
        glm::vec4 rect;
        std::memcpy(&rect, pass.parameters.data(), sizeof(rect));
        auto& bytes = pass.buffers.front();
        for (const auto& item : elements)
        {
            const auto bounds = Bounds(mesh, item.transform).aabb;
            if (bounds.min.x > rect.x + rect.z || bounds.max.x < rect.x ||
                bounds.min.z > rect.y + rect.w || bounds.max.z < rect.y)
            { ++pass.filter.windowCulled; continue; }
            if (pass.stamps.empty() || pass.stamps.back().group != group)
            {
                auto& batch = pass.stamps.emplace_back();
                batch.group = group;
                batch.mesh = &mesh;
                batch.shader = material.GetPassShader(d.usage);
                batch.first = pass.instanceCount;
                batch.uv = Vector(material, "stampUVRect");
                batch.shape = Vector(material, "tireShape");
                for (const auto& field : material.m_Config.definition->fields)
                    if (field.IsTexture())
                        for (unsigned k = 0; k < batch.textures.size(); ++k)
                            if (field.semantic == Vans::VansStampTextureSemantics[k])
                                batch.textures[k] = material.m_FieldTextures.at(field.key).front();
            }
            auto& batch = pass.stamps.back();
            const auto& stamp = *item.stamp;
            const bool foot = stamp.kind == VansStampInput::Kind::Foot;
            VansStampInstanceGPU packed;
            packed.model = item.transform;
            packed.color = Vector(material, foot ? "footTint" : "tireTint");
            if (!foot) packed.color.w = float(Vans::ReadSerializedNumber(
                *Vans::FindObjectField(material.m_Config.values.parameters, "treadRepeatMeters"), 0));
            packed.data = {stamp.phaseStart, stamp.phaseEnd, foot ? -1.0f : stamp.load, stamp.depth};
            const auto offset = bytes.size();
            bytes.resize(offset + sizeof(packed));
            std::memcpy(bytes.data() + offset, &packed, sizeof(packed));
            ++pass.instanceCount;
            ++batch.count;
        }
    }
}
}

void VansFrameDraws::Seal(VansFrameDrawSnapshot& output, VansProjectRenderPassFrameInput& passes)
{
    VANS_ASSERT_MAIN_THREAD();
    if (m_Closed) return;
    m_Closed = true;
    output.meshes.clear();
    output.stats = m_Stats;
    output.meshes.reserve(m_Stats.instances);
    for (auto& request : m_Requests)
    {
        auto& material = *request.material;
        if (request.stamp)
        {
            CollectStamps(passes, material, *request.mesh, request.group, request.instances);
            continue;
        }
        for (const auto& item : request.instances)
        {
            auto& draw = output.meshes.emplace_back();
            draw.mesh = request.mesh;
            draw.gbuffer = material.GetPassShader(VansPass::GBUFFER);
            if (request.shadows)
            {
                draw.cascade = material.GetPassShader(VansPass::SHADOW);
                draw.punctual = material.GetPassShader(VansPass::PUNCTUAL_SHADOW);
            }
            if (const auto& skin = material.m_Skin)
            {
                draw.textureLayout = skin->m_SkinOwnedLayout;
                draw.textureSet = skin->m_SkinOwnedDescSets.front();
            }
            draw.materialIndex = material.GetGlobalMaterialIndex();
            draw.orderGroup = request.group;
            draw.transform = item.transform;
            draw.previous = item.previous.value_or(item.transform);
            draw.history = item.previous.has_value();
            draw.bounds = Bounds(*draw.mesh, draw.transform);
        }
    }
    if (m_Stats.stampCount && ProfileDrawPackets())
        for (const auto& pass : passes.passes)
            if (!pass.stamps.empty() || pass.filter.windowCulled)
                VANS_LOG("[SubmitDraw] SurfaceStamp accepted=" << m_Stats.accepted << " rejected=" << m_Stats.rejected
                    << " stamps=" << m_Stats.stampCount << " groups=" << m_Stats.stampDraws
                    << " batches=" << pass.stamps.size() << " culled=" << pass.filter.windowCulled
                    << " instanceBytes=" << pass.instanceCount * sizeof(VansStampInstanceGPU));
    m_Requests.clear();
}

void VansScene::PrepareFrameDraws(const VansRenderSceneFrameSnapshot& scene, const GlobalStateData& opaque,
    const GlobalStateData& cascade, const GlobalStateData& punctual)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
    const auto& draws = scene.frameDraws.meshes;
    m_PreparedFrameDraws.resize(draws.size());
    if (draws.empty()) return;
    auto& device = *static_cast<VansVKDevice*>(m_GraphicsDevice);
    const auto slot = device.GetFrameResourceSlot();
    const auto first = m_TransformSlotAllocator.GetMaxCapacity();
    auto& storage = m_InstanceTransformDataBuffers.at(slot);
    std::vector<VkDescriptorSetLayout> layouts{GetGlobalDescriptorSetLayout(), GetEmptyPassLayout(),
        GetObjectDescriptorSetLayout(), GetVertexDeformationDescriptorSetLayout()};
    std::vector<VkDescriptorSet> sets{GetGlobalDescriptorSet(), GetEmptyPassDescriptorSet(),
        GetObjectDescriptorSet(), GetVertexDeformationDescriptorSet()};
    for (unsigned i = 0; i < draws.size(); ++i)
    {
        const auto& d = draws[i];
        auto& packets = m_PreparedFrameDraws[i];
        const unsigned transform = first + i;
        ModelDataStruct model{};
        model.ModelMatrix = d.transform;
        model.NormalMatrix = glm::transpose(glm::inverse(d.transform));
        model.PrevModelMatrix = d.previous;
        model.Postion = d.transform[3];
        model.Scale = {glm::length(glm::vec3(d.transform[0])), glm::length(glm::vec3(d.transform[1])),
            glm::length(glm::vec3(d.transform[2])), 1};
        storage.UpdateMapped(&model, transform * sizeof(model), sizeof(model));
        const auto build = [&](VansGraphicsShader* shader, const GlobalStateData& state, VansDrawPacket& packet)
        {
            packet.Reset();
            if (!shader) return;
            const auto& source = shader->PublishDrawBinding(*d.mesh, layouts);
            if (!source.passBinding->instancedDrawEligible || sets.size() != layouts.size() ||
                std::any_of(sets.begin(), sets.end(), [](auto set) { return !set; }))
                throw std::runtime_error("Invalid submitted mesh bindings");
            const auto& native = shader->PrepareNativeDrawBinding(device.GetLogicDevice(), source, state);
            packet.pipeline = native.pipeline;
            packet.pipelineLayout = native.pipelineLayout;
            packet.pipelineHash = native.pipelineHash;
            packet.SetDescriptorSets(sets);
            packet.geometry = d.mesh->GetDrawGeometry();
            packet.instanceData = {int(transform), d.materialIndex, d.history ? 0u : 0x80000000u, 0};
            packet.stableOrder = scene.opaqueDraws.size() + i;
            packet.orderGroup = d.orderGroup;
        };
        if (d.textureSet)
        {
            layouts.push_back(d.textureLayout);
            sets.push_back(d.textureSet);
        }
        build(d.gbuffer, opaque, packets[0]);
        if (d.textureSet)
        {
            layouts.pop_back();
            sets.pop_back();
        }
        build(d.cascade, cascade, packets[1]);
        build(d.punctual, punctual, packets[2]);
    }
}

void VansScene::AppendFrameShadows(const glm::mat4& projection, bool punctual, int view, VansShadowDrawSubmissionList& output)
{
    if (m_PreparedFrameDraws.empty()) return;
    const auto& scene = static_cast<VansVKDevice*>(m_GraphicsDevice)->GetCurrentRenderSceneSnapshot();
    const VansRenderClipFrustum frustum(projection);
    const auto firstInstance = output.instanceData.size(), firstBatch = output.batches.size();
    const VansDrawPacket* prior = nullptr;
    for (size_t i = 0; i < m_PreparedFrameDraws.size(); ++i)
    {
        const auto& packet = m_PreparedFrameDraws[i][punctual ? 2 : 1];
        if (!packet.pipeline || !frustum.Intersects(scene.frameDraws.meshes[i].bounds)) continue;
        if (prior && prior->orderGroup == packet.orderGroup)
        {
            ++output.batches.back().instanceCount;
            ++output.dynamicBatches.back().instanceCount;
        }
        else
        {
            output.batches.push_back({&packet, static_cast<unsigned>(output.instanceData.size()), 1});
            output.dynamicBatches.push_back(output.batches.back());
        }
        prior = &packet;
        auto instance = packet.instanceData;
        instance.passUser0 = view;
        output.instanceData.push_back(instance);
    }
    if (ProfileDrawPackets())
        VANS_LOG("[SubmitDraw] " << (punctual ? "Punctual" : "Cascade") << " view=" << view
            << " batches=" << output.batches.size() - firstBatch << " firstInstance=" << firstInstance
            << " visible=" << output.instanceData.size() - firstInstance);
}
}
