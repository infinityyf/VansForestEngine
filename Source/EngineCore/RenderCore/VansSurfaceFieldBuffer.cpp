#include "VansMaterial.h"
#include "VansShaderManager.h"
#include "../AssetCore/VansBuiltInAssetCatalog.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
using Value = Vans::VansSerializedValue;
using Type = Vans::VansShaderFieldType;

std::uint32_t EncodeScalar(const Vans::VansShaderField& field, const Value& value)
{
    if (field.type == Type::Bool) return value.boolValue ? 1u : 0u;
    if (field.type == Type::Int) return static_cast<std::uint32_t>(value.intValue);
    if (field.type == Type::Enum)
        return static_cast<std::uint32_t>(std::find(field.choices.begin(), field.choices.end(), value.stringValue)
            - field.choices.begin());
    const auto number = static_cast<float>(ReadSerializedNumber(value));
    std::uint32_t bits;
    static_assert(sizeof(bits) == sizeof(number));
    std::memcpy(&bits, &number, sizeof(bits));
    return bits;
}

std::uint32_t RecordSize(const Vans::VansShaderAuthoringAsset& shader)
{
    return shader.parameterWords + ((shader.textureCount + 3u) & ~3u);
}

// 内部固定表使用现有物理布局，其余声明按字段顺序分配。即使默认图相同也保留独立槽位。
using Slots = std::array<std::string_view, 5>;
Slots FixedSlots(const std::string& surface)
{
    if (surface == "PBR") return {"basecolor","normal","metallic","roughness","ao"};
    if (surface == "Skin") return {"basecolor","normal","cavity","roughness","scatter_mask"};
    if (surface == "Subsurface") return {"basecolor","normal","thickness","roughness","basecolor"};
    if (surface == "Cloth") return {"basecolor","normal","basecolor","roughness","ao"};
    if (surface == "PBREmissive") return {"basecolor","normal","metallic","roughness","emissive"};
    if (surface == "Emissive") return {"emissive","emissive","emissive","emissive","emissive"};
    return {};
}

int AuxiliarySlot(const std::string& surface, std::string_view semantic)
{
    constexpr std::string_view glass[] = {"basecolor","normal","roughness","thickness","reflection","","","emissive"};
    constexpr std::string_view decal[] = {"basecolor","normal","roughness","coverage","noise"};
    if (!semantic.empty() && surface == "Glass")
        for (int i = 0; i < 8; ++i) if (glass[i] == semantic) return i;
    if (!semantic.empty() && surface == "Decal")
        for (int i = 0; i < 5; ++i) if (decal[i] == semantic) return i;
    return -1;
}
}

std::size_t VansMaterialManager::AdditionalSurfaceSlots(const std::vector<VansAsset*>& materials)
{
    // 先为声明的可换图字段留位。固定行已经覆盖的语义不再占用第二个槽。
    std::size_t count = 0;
    for (auto* asset : materials)
    {
        const auto& shader = static_cast<VansMaterial*>(asset)->m_Config.definition;
        if (!shader || shader->surface.empty()) continue;
        const auto slots = FixedSlots(shader->surface);
        for (const auto& field : shader->fields)
            if (field.IsTexture() && (field.arraySize || field.semantic.empty() ||
                std::find(slots.begin(), slots.end(), field.semantic) == slots.end()))
                count += std::max(1u, field.arraySize);
    }
    return count;
}

bool VansMaterialManager::BindSurfaceTextures(VansMaterial& material, const VansMaterial& candidate,
    std::string& error, std::vector<VansTexture*>* initial)
{
    const auto& shader = *candidate.m_Config.definition;
    const int index = material.GetGlobalMaterialIndex();
    if (!material.m_FieldBase || index < 0)
    { error = "Unprepared material: " + material.m_AssetName; return false; }
    const auto slots = FixedSlots(shader.surface);
    auto custom = candidate.m_CustomMaterialPayload;
    custom.textureIndices = glm::ivec4(-1);
    std::vector<std::uint32_t> bindings(shader.textureCount, UINT32_MAX);
    std::vector<VansTexture*> dependencies;
    std::vector<std::pair<std::uint32_t,VansTexture*>> updates;
    std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
    const auto count = initial ? initial->size() : m_GlobalBindlessTable.Textures().size();
    auto additional = material.m_AdditionalBindings;
    std::size_t used = 0, next = count;
    for (const auto& field : shader.fields)
    {
        if (!field.IsTexture()) continue;
        const auto& elements = candidate.m_FieldTextures.at(field.key);
        for (std::size_t i = 0; i < elements.size(); ++i)
        {
            auto* texture = elements[i];
            if (!texture) continue;
            if (!texture->GetImage().GetImageView() || !texture->GetImage().GetSampler())
            { error = "Unprepared texture: " + material.m_AssetName + "." + field.key; return false; }
            dependencies.push_back(texture);
            auto& binding = bindings.at(field.offset + i);
            if (!field.arraySize && !field.semantic.empty())
                for (unsigned k = 0; k < slots.size(); ++k)
                    if (slots[k] == field.semantic)
                    {
                        const auto fixed = index * 5u + k;
                        if (fixed >= count) { error = "Missing fixed material texture slot"; return false; }
                        binding = std::min(binding, fixed);
                        updates.emplace_back(fixed, texture);
                    }
            if (binding == UINT32_MAX)
            {
                if (used == additional.size())
                {
                    if (next >= MAX_BINDLESS_TEXTURES)
                    { error = "Material texture capacity exceeded: " + material.m_AssetName + "." + field.key; return false; }
                    additional.push_back(static_cast<std::uint32_t>(next++));
                }
                binding = additional[used++];
                updates.emplace_back(binding, texture);
            }
            const auto aux = AuxiliarySlot(shader.surface, field.semantic);
            if (aux >= 0 && aux < 4) custom.textureIndices[aux] = static_cast<int>(binding);
            if (aux >= 4) custom.values[5][aux - 4] = static_cast<float>(binding);
        }
    }
    const auto size = RecordSize(shader);
    if (size > material.m_FieldCapacity)
    {
        const auto end = m_SurfaceFields.size() + size;
        if (end * sizeof(std::uint32_t) > m_FrameMaterialBuffers.front().surfaceFields.GetBufferSize())
        { error = "Shader layout exceeds live buffer capacity: " + material.m_AssetName; return false; }
        material.m_FieldBase = static_cast<std::uint32_t>(m_SurfaceFields.size());
        material.m_FieldCapacity = size;
        m_SurfaceFields.resize(end);
        m_SurfaceFields.at(index * 4u + shader.FieldTableColumn()) = material.m_FieldBase;
    }
    // 容量、所有图像及固定槽检查结束后再发布，未用的槽不继续持有被替换的贴图。
    for (; used < additional.size(); ++used) updates.emplace_back(additional[used], m_RuntimePbrFallback);
    for (const auto& [slot, texture] : updates)
    {
        if (initial)
        {
            if (slot == initial->size()) initial->push_back(texture);
            else initial->at(slot) = texture;
        }
        else if (slot == m_GlobalBindlessTable.Textures().size()) m_GlobalBindlessTable.Append(texture);
        else SetGlobalBindlessTextureLocked(slot, texture);
    }
    material.m_AdditionalBindings = std::move(additional);
    std::copy(bindings.begin(), bindings.end(), m_SurfaceFields.begin() + material.m_FieldBase + shader.parameterWords);
    if (shader.surface == "Glass" || shader.surface == "Decal")
        m_GlobalCustomMaterialParamData.at(index) = material.m_CustomMaterialPayload = custom;
    material.SetSampledTextureDependencies(VansMaterialTextureDomain::Bindless, std::move(dependencies));
    return true;
}

void VansMaterialManager::WriteSurfaceParameters(VansMaterial& material)
{
    const auto& config = material.m_Config;
    const auto& definition = *config.definition;
    const auto base = material.m_FieldBase;
    if (!base || base + RecordSize(definition) > m_SurfaceFields.size())
        throw std::runtime_error("Invalid material field range: " + material.m_AssetName);
    for (const auto& field : definition.fields)
    {
        if (field.IsTexture() || field.type == Type::SkinProfile) continue;
        const auto* value = FindObjectField(config.values.parameters, field.key);
        if (!value) throw std::runtime_error("Missing material field: " + material.m_AssetName + "." + field.key);
        for (std::uint32_t i = 0; i < std::max(1u, field.arraySize); ++i)
        {
            const auto& element = field.arraySize ? value->arrayItems.at(i) : *value;
            const auto offset = base + field.offset + i * field.stride;
            for (std::uint32_t lane = 0; lane < field.width; ++lane)
                m_SurfaceFields.at(offset + lane) = EncodeScalar(field, field.width == 1 ? element : element.arrayItems.at(lane));
        }
    }
    material.m_FieldValuesDirty = false;
}

void VansMaterialManager::PrepareSurfaceFields(const std::vector<VansAsset*>& assets,
    std::vector<VansTexture*>& textures)
{
    // 每行的四个地址对应四个已有的索引空间，地址零保留给无字段程序。
    const auto count = std::max<std::size_t>({assets.size(), m_GlobalPBRParamData.size(), 1u});
    m_SurfaceFields.assign(4 * count, 0);
    const auto allocate = [&](const Vans::VansShaderAuthoringAsset& shader, int index) {
        const auto address = static_cast<std::size_t>(index) * 4 + shader.FieldTableColumn();
        const auto begin = m_SurfaceFields.size();
        const auto end = begin + RecordSize(shader);
        if (index < 0 || address >= 4 * count || m_SurfaceFields[address] || end > (128u << 20) / sizeof(std::uint32_t))
            throw std::runtime_error("Overlapping or out-of-range material field record");
        m_SurfaceFields[address] = static_cast<std::uint32_t>(begin);
        m_SurfaceFields.resize(end);
        return static_cast<std::uint32_t>(begin);
    };
    int directIndex = 0;
    for (auto* asset : assets)
    {
        auto& material = *static_cast<VansMaterial*>(asset);
        const auto& shader = material.m_Config.definition;
        if (!shader || shader->surface.empty()) continue;
        if (shader->FieldTableColumn() == 3) material.SetGlobalMaterialIndex(directIndex++);
        const int index = material.GetGlobalMaterialIndex();
        material.m_FieldBase = allocate(*shader, index);
        material.m_FieldCapacity = RecordSize(*shader);
        material.m_AdditionalBindings.clear();
        WriteSurfaceParameters(material);
        std::string error;
        if (!BindSurfaceTextures(material, material, error, &textures)) throw std::runtime_error(error);
    }

    // 运行时导入网格只预留默认表面的固定行，不为 Timeline 克隆材质。
    const auto* entry = VansShaderManager::Get().FindProjectShaderEntry(Vans::VansBuiltInAssetCatalog::LitShader,
        VansPass::GBUFFER);
    if (entry && entry->definition)
    {
        const auto& shader = *entry->definition;
        for (const auto index : m_FreeRuntimePBRIndices)
        {
            const auto base = allocate(shader, index) + shader.parameterWords;
            for (const auto& field : shader.fields)
                if (field.IsTexture())
                {
                    const auto slots = FixedSlots(shader.surface);
                    const auto found = std::find(slots.begin(), slots.end(), field.semantic);
                    const int fixed = found == slots.end() ? -1 : static_cast<int>(found - slots.begin());
                    if (fixed < 0) throw std::runtime_error("Unmapped imported Lit texture: " + field.key);
                    m_SurfaceFields.at(base + field.offset) = index * 5 + fixed;
                }
        }
    }
}
}
