#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansReflectionProbeTerrainDecals.h"
#include "../Decal/VansSplineDecalGeometry.h"
#include "../VansScene.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace VansGraphics
{
    namespace
    {
        constexpr uint32_t GridMaxAxis = 256;
        constexpr float GridCellMeters = 8.0f;
        constexpr VkDeviceSize MaxBufferBytes = 16 * 1024 * 1024;

        struct alignas(16) CaptureDecalTriangle
        {
            VansSplineDecalProjection projection;
            glm::vec4 fadeRange;
            glm::ivec4 material;
        };
        static_assert(sizeof(CaptureDecalTriangle) == 96);
    }

    bool VansReflectionProbeTerrainDecals::Initialize(const VansScene& scene, float terrainSize, bool includeProjected)
    {
        if (!std::isfinite(terrainSize) || terrainSize <= 0.0f) return false;
        auto sources = includeProjected ? scene.CollectProjectedSplineDecals(
            m_Device, VansProjectedSplineDecalPrograms::ResolveBuiltIns()) :
            std::vector<VansProjectedSplineDecalSource>{};
        std::stable_sort(sources.begin(), sources.end(), [](const auto& a, const auto& b) {
            return a.priority < b.priority;
        });

        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(m_Device.GetPhysicalDevice(), &properties);
        const auto maxBytes = std::min(MaxBufferBytes, VkDeviceSize(properties.limits.maxStorageBufferRange));
        const auto axis = static_cast<uint32_t>(std::clamp(std::ceil(terrainSize / GridCellMeters),
            1.0f, float(GridMaxAxis)));
        const auto cellCount = size_t(axis) * axis;
        const size_t headerWords = 1 + cellCount * 2;
        if (headerWords > maxBytes / sizeof(uint32_t)) return false;
        const size_t maxReferences = maxBytes / sizeof(uint32_t) - headerWords;
        const float half = terrainSize * 0.5f;
        const float guard = terrainSize * 1e-6f;
        const auto cell = [half, terrainSize, axis](float value) {
            const float coordinate = std::clamp((value + half) / terrainSize, 0.0f, 1.0f);
            return std::min(static_cast<uint32_t>(coordinate * float(axis)), axis - 1);
        };
        std::vector<CaptureDecalTriangle> triangles;
        std::vector<std::vector<uint32_t>> cells(sources.empty() ? 0 : cellCount);
        size_t references = 0;
        bool overflow = false;
        const auto& materials = m_Device.GetCurrentRenderSceneSnapshot().materials;
        for (const auto& source : sources)
        {
            const bool road = source.spline->mode == Vans::VansPcgSplineSurfaceMode::RoadDecal;
            const auto& buffer = road ? materials.pbr : materials.custom;
            const size_t stride = road ? sizeof(VansBasePBRParam) : sizeof(VansCustomMaterialPayload);
            if (source.materialIndex < 0 || !buffer.bytes || buffer.elementStride != stride ||
                size_t(source.materialIndex) >= buffer.bytes->size() / stride) return false;
            int32_t dotBits = 0;
            static_assert(sizeof(dotBits) == sizeof(source.minimumDot));
            std::memcpy(&dotBits, &source.minimumDot, sizeof(dotBits));
            const glm::ivec4 material(source.materialIndex, road ? 1 : 0, dotBits, 0);
            const glm::vec4 fade(SplineDecalFadeRange(*source.spline), 0.0f);
            VisitSplineDecalProjections(*source.spline, [&](const auto& projection, const auto& positions, float) {
                if (overflow) return;
                const auto lo = glm::min(positions[0], glm::min(positions[1], positions[2]));
                const auto hi = glm::max(positions[0], glm::max(positions[1], positions[2]));
                if (hi.x < -half || lo.x > half || hi.z < -half || lo.z > half) return;
                const uint32_t x0 = cell(lo.x - guard), x1 = cell(hi.x + guard);
                const uint32_t z0 = cell(lo.z - guard), z1 = cell(hi.z + guard);
                const size_t count = size_t(x1 - x0 + 1) * (z1 - z0 + 1);
                if (count > maxReferences - references || triangles.size() >= maxBytes / sizeof(CaptureDecalTriangle))
                {
                    overflow = true;
                    return;
                }
                const auto index = static_cast<uint32_t>(triangles.size());
                triangles.push_back({projection, fade, material});
                references += count;
                for (uint32_t z = z0; z <= z1; ++z)
                    for (uint32_t x = x0; x <= x1; ++x)
                        cells[size_t(z) * axis + x].push_back(index);
            });
            if (overflow) return false;
        }

        const bool hasTriangles = !triangles.empty();
        if (!hasTriangles) triangles.emplace_back();
        const auto upload = [&](VansVKBuffer& buffer, const void* data, VkDeviceSize bytes) {
            return buffer.CreatVulkanBuffer(m_Device.GetLogicDevice(), bytes, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                buffer.SetBufferData(data, 0, bytes);
        };
        const uint32_t emptyAxis = 0;
        if (!upload(m_EmptyGrid, &emptyAxis, sizeof(emptyAxis)) ||
            !upload(m_Triangles, triangles.data(), triangles.size() * sizeof(CaptureDecalTriangle))) return false;
        if (hasTriangles)
        {
            std::vector<uint32_t> grid(headerWords);
            grid.reserve(headerWords + references);
            grid[0] = axis;
            for (size_t i = 0; i < cells.size(); ++i)
            {
                grid[1 + i * 2] = static_cast<uint32_t>(grid.size() - 1);
                grid[2 + i * 2] = static_cast<uint32_t>(cells[i].size());
                grid.insert(grid.end(), cells[i].begin(), cells[i].end());
            }
            if (!upload(m_Grid, grid.data(), grid.size() * sizeof(uint32_t))) return false;
        }

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
        if (!descriptors->CreateDesciptorSetLayout(bindings, m_Layout) ||
            !descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(hasTriangles ? 2 : 1, m_Layout),
                m_Sets, VansDescriptorLifetimeRole::ScenePersistent)) return false;
        descriptors->BeginDescriptorUpdate();
        for (size_t i = 0; i < m_Sets.size(); ++i)
        {
            const auto& grid = i ? m_Grid : m_EmptyGrid;
            descriptors->WriteBufferDescriptor(m_Sets[i], 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{m_Triangles.GetNativeBuffer(), 0, m_Triangles.GetBufferSize()}});
            descriptors->WriteBufferDescriptor(m_Sets[i], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{grid.GetNativeBuffer(), 0, grid.GetBufferSize()}});
        }
        descriptors->CommitDescriptorUpdates();
        return true;
    }

    VansReflectionProbeTerrainDecals::~VansReflectionProbeTerrainDecals()
    {
        if (m_Layout)
        {
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            if (!m_Sets.empty()) descriptors->DestroyDescriptorSet(m_Sets);
            descriptors->ReleaseDescriptorSetLayout(m_Layout);
        }
        auto& device = m_Device.GetLogicDevice();
        for (auto* buffer : {&m_Grid, &m_EmptyGrid, &m_Triangles})
            if (buffer->GetNativeBuffer()) buffer->DestroyVulkanBuffer(device);
    }
}
