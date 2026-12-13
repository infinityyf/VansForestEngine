#include "VansTerrainRvtDecals.h"
#include "VansTerrainRvtPairSelection.h"

#include "../BRDFData/VansPBR.h"
#include "../VansRenderBounds.h"
#include "../VansRenderFrame.h"
#include "../VansRenderNode.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansShaderManager.h"
#include "../TerrainCore/VansTerrainRvtFeedback.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../Util/VansProfiler.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../../../EngineAssets/Shaders/Terrain/TerrainRvtLayout.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace VansGraphics
{
    namespace
    {
        constexpr uint32_t BuildBudget = 3;
        constexpr uint32_t DetailAxisScale = 16;
        constexpr float DetailFadeFrames = 6.0f;
        constexpr VkFormat AtlasFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkExtent3D AtlasExtent{PCG_RVT_DECAL_PAGE_EXTENT * PCG_RVT_DECAL_ATLAS_COLUMNS,
            PCG_RVT_DECAL_PAGE_EXTENT * PCG_RVT_DECAL_ATLAS_ROWS, 1};
        static_assert(AtlasExtent.width <= 4096 && AtlasExtent.height <= 4096);
        constexpr float BoundsInset = 0.0001f;
        constexpr float ResolvePixelPadding = 2.0f;

        glm::vec2 XZ(const glm::vec3& value)
        {
            return {value.x, value.z};
        }

        bool Intersects(const glm::vec2& aMin, const glm::vec2& aMax,
            const glm::vec2& bMin, const glm::vec2& bMax)
        {
            return glm::all(glm::lessThanEqual(aMin,bMax)) && glm::all(glm::lessThanEqual(bMin,aMax));
        }

        bool SameAddress(const TerrainRvtPageInfo& a, const TerrainRvtPageInfo& b)
        {
            return a.mip == b.mip && a.x == b.x && a.z == b.z;
        }

        uint32_t PageKey(const TerrainRvtPageInfo& page)
        {
            constexpr uint32_t axis = PCG_RVT_DECAL_MAX_AXIS;
            return (page.mip * axis + page.x) * axis + page.z + 1;
        }

        uint32_t RouteBucket(uint32_t key)
        {
            key ^= key >> 16;
            key *= 0x7feb352du;
            key ^= key >> 15;
            return key & (PCG_RVT_DECAL_ROUTE_CAPACITY - 1);
        }

        uint32_t PageCell(float position, float terrainSize, uint32_t axis)
        {
            return static_cast<uint32_t>(std::clamp(std::floor((position/terrainSize+0.5f)*axis),
                0.0f,static_cast<float>(axis-1)));
        }

        uint32_t CoverageIndex(uint32_t baseAxis, const TerrainRvtPageInfo& page)
        {
            const uint32_t axis = baseAxis >> page.mip;
            return (baseAxis * baseAxis - axis * axis) * 4 / 3 + page.z * axis + page.x;
        }

        uint32_t RootMip(uint32_t axis)
        {
            uint32_t mip = 0;
            for (; axis > 1; axis >>= 1)
                ++mip;
            return mip;
        }

        TerrainRvtPageInfo ParentAtMip(const TerrainRvtPageInfo& page, uint32_t mip)
        {
            const uint32_t shift = mip - page.mip;
            return {mip, page.x >> shift, page.z >> shift};
        }

        const uint8_t* MaterialBytes(const VansRenderMaterialBufferSnapshot& buffer,
            int index, size_t expectedStride)
        {
            if (index < 0 || !buffer.bytes || expectedStride == 0 || buffer.elementStride != expectedStride ||
                static_cast<size_t>(index) >= buffer.bytes->size()/expectedStride)
                return nullptr;
            return buffer.bytes->data() + static_cast<size_t>(index)*expectedStride;
        }
    }

    int VansDecalSortPriority(const VansRenderNode& node, const VansRenderMaterialFrameData& materials)
    {
        if (node.m_DecalSortPriority)
            return *node.m_DecalSortPriority;
        if (node.m_UsesRoadDecalPass || !node.m_Material)
            return 0;
        VansCustomMaterialPayload payload;
        const auto* bytes = MaterialBytes(materials.custom,node.m_Material->GetGlobalMaterialIndex(),sizeof(payload));
        if (!bytes)
            return 0;
        std::memcpy(&payload,bytes,sizeof(payload));
        const float value = payload.values[2].x;
        return std::isfinite(value) ? static_cast<int>(std::round(std::clamp(value,-32768.0f,32767.0f))) : 0;
    }

    VansProjectedSplineDecalPrograms VansProjectedSplineDecalPrograms::ResolveBuiltIns()
    {
        const auto& shaders = VansShaderManager::Get();
        return {shaders.FindGraphicsShader("RoadDecal"), shaders.FindGraphicsShader("SplineDecal")};
    }

    VansTerrainRvtDecals::VansTerrainRvtDecals(VansVKDevice& device)
        : m_Device(device), m_ProjectedPrograms(VansProjectedSplineDecalPrograms::ResolveBuiltIns()),
          m_Resolve(VansShaderManager::Get().FindGraphicsShader("TerrainRvtDecalResolve")),
          m_FrameSlots(device.GetConfiguredFramesInFlight())
    {
        m_BakeSets.reserve(m_Frames.size());
    }

    VansTerrainRvtDecals::~VansTerrainRvtDecals()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_BakeSets);
        if (m_BakeLayout != VK_NULL_HANDLE)
            descriptors->ReleaseDescriptorSetLayout(m_BakeLayout);
        for (auto& frame : m_Frames)
            DestroyFrameResources(frame);
        m_Atlas.DestroyVulkanImage(m_Device.GetLogicDevice());
    }

    void VansTerrainRvtDecals::DestroyFrameResources(Frame& frame)
    {
        auto& device = m_Device.GetLogicDevice();
        frame.route.DestroyVulkanBuffer(device);
        frame.work.DestroyVulkanBuffer(device);
        frame = {};
    }

    bool VansTerrainRvtDecals::GrowFrameSlotsAtIdle(uint32_t frameSlots)
    {
        if (frameSlots <= m_FrameSlots)
            return true;
        if (m_Bake)
        {
            if (!AllocateBakeSets(frameSlots))
                return false;
            WriteBakeAtlasDescriptors(m_FrameSlots);
        }
        m_FrameSlots = frameSlots;
        return true;
    }

    void VansTerrainRvtDecals::ShrinkFrameSlotsAtIdle(uint32_t frameSlots)
    {
        if (frameSlots >= m_FrameSlots)
            return;
        if (frameSlots < m_BakeSets.size())
        {
            std::vector<VkDescriptorSet> retired(m_BakeSets.begin() + frameSlots, m_BakeSets.end());
            VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(retired);
            m_BakeSets.resize(frameSlots);
        }
        for (uint32_t slot = frameSlots; slot < m_FrameSlots; ++slot)
            DestroyFrameResources(m_Frames[slot]);
        m_FrameSlots = frameSlots;
    }

    bool VansTerrainRvtDecals::EnsureBuffer(VansVKBuffer& buffer, VkDeviceSize bytes)
    {
        if (buffer.GetNativeBuffer() != VK_NULL_HANDLE && buffer.GetBufferSize() >= bytes)
            return true;
        VkDevice device = m_Device.GetLogicDevice();
        VansVKBuffer replacement;
        if (!replacement.CreatVulkanBuffer(device,bytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            return false;
        buffer.DestroyVulkanBuffer(device);
        buffer = std::move(replacement);
        return true;
    }

    void VansTerrainRvtDecals::WriteDescriptorBindings(Frame& frame, VkDescriptorSet set)
    {
        if (frame.boundSet == set && frame.boundRoute == frame.route.GetNativeBuffer())
            return;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteBufferDescriptor(set,PCG_RVT_DECAL_ROUTE_BINDING,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{frame.route.GetNativeBuffer(),0,frame.route.GetBufferSize()}});
        descriptors->WriteImageDescriptor(set,PCG_RVT_DECAL_ATLAS_BINDING,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{m_Atlas.GetSampler(),m_Atlas.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();
        frame.boundSet = set;
        frame.boundRoute = frame.route.GetNativeBuffer();
    }

    bool VansTerrainRvtDecals::AllocatePool(VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout terrainLayout)
    {
        if (m_Bake)
            return true;
        if (m_AllocationFailed)
            return false;
        m_AllocationFailed = true;
        VkFormatProperties format{};
        vkGetPhysicalDeviceFormatProperties(m_Device.GetPhysicalDevice(),AtlasFormat,&format);
        constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(m_Device.GetPhysicalDevice(),&properties);
        if ((format.optimalTilingFeatures&required) != required ||
            std::max(AtlasExtent.width,AtlasExtent.height) > properties.limits.maxImageDimension2D)
            return false;

        VkDevice device = m_Device.GetLogicDevice();
        if (!m_Atlas.CreateVulkanImage(device,AtlasExtent,AtlasFormat,1,1,VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_SAMPLE_COUNT_1_BIT,
            false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            return false;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
        };
        if (!descriptors->CreateDesciptorSetLayout(bindings,m_BakeLayout) ||
            !AllocateBakeSets(m_FrameSlots))
            return false;
        auto* shader = VansShaderManager::Get().FindComputeShader("TerrainRvtDecalBake");
        if (!shader || !shader->GetComputePipeline(device,{globalLayout,terrainLayout,m_BakeLayout}))
            return false;
        WriteBakeAtlasDescriptors(0u);
        m_Bake = shader;
        m_AllocationFailed = false;
        return true;
    }

    bool VansTerrainRvtDecals::AllocateBakeSets(uint32_t frameSlots)
    {
        std::vector<VkDescriptorSet> sets;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (!descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(frameSlots - m_BakeSets.size(), m_BakeLayout),
            sets, VansDescriptorLifetimeRole::ScenePersistent))
            return false;
        m_BakeSets.insert(m_BakeSets.end(), sets.begin(), sets.end());
        return true;
    }

    void VansTerrainRvtDecals::WriteBakeAtlasDescriptors(uint32_t firstSlot)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for (std::size_t slot = firstSlot; slot < m_BakeSets.size(); ++slot)
            descriptors->WriteImageDescriptor(m_BakeSets[slot], 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{VK_NULL_HANDLE, m_Atlas.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();
    }

    const VansTerrainRvtDecals::Geometry& VansTerrainRvtDecals::GetGeometry(
        const std::shared_ptr<const Vans::VansPcgSplineSurface>& surface)
    {
        auto [entry, inserted] = m_Geometry.try_emplace(surface.get());
        auto& geometry = entry->second;
        if (!inserted)
            return geometry;
        geometry.surface = surface;
        geometry.fadeRange = SplineDecalFadeRange(*surface);
        geometry.minimum = glm::vec2(std::numeric_limits<float>::max());
        geometry.maximum = -geometry.minimum;
        geometry.triangles.reserve(surface->indices.size()/3);
        VisitSplineDecalProjections(*surface,[&](const VansSplineDecalProjection& projection,
            const std::array<glm::vec3,3>& positions,float) {
            glm::vec2 a = XZ(positions[0]), b = XZ(positions[1]), c = XZ(positions[2]);
            const glm::vec2 minimum = glm::min(a,glm::min(b,c));
            const glm::vec2 maximum = glm::max(a,glm::max(b,c));
            geometry.minimum = glm::min(geometry.minimum,minimum);
            geometry.maximum = glm::max(geometry.maximum,maximum);
            const glm::vec3 volumeMinimum = glm::min(positions[0],glm::min(positions[1],positions[2])) -
                glm::vec3(BoundsInset,projection.originDepth.w+BoundsInset,BoundsInset);
            const glm::vec3 volumeMaximum = glm::max(positions[0],glm::max(positions[1],positions[2])) +
                glm::vec3(BoundsInset);
            geometry.triangles.push_back({projection,minimum,maximum,volumeMinimum,volumeMaximum});
        });
        return geometry;
    }

    VansTerrainRvtDecals::PagePlan VansTerrainRvtDecals::PlanPage(const TerrainRvtPageInfo& address,
        float terrainSize, uint32_t baseAxis, const std::vector<VansProjectedSplineDecalSource>& sources,
        const VansRenderMaterialFrameData& materials)
    {
        PagePlan result;
        result.boundsMinimum = glm::vec3(std::numeric_limits<float>::max());
        result.boundsMaximum = -result.boundsMinimum;
        const float side = terrainSize / static_cast<float>(baseAxis >> address.mip);
        const float step = side / PCG_RVT_DECAL_PAGE_SIZE;
        const glm::vec2 origin = glm::vec2(address.x, address.z) * side - terrainSize * 0.5f;
        const glm::vec2 minimum = origin - step * PCG_RVT_DECAL_GUARD_SIZE;
        const glm::vec2 maximum = origin + side + step * PCG_RVT_DECAL_GUARD_SIZE;
        result.recipe.world = glm::vec4(origin, step, 0.0f);

        for (const auto& source : sources)
        {
            const auto& geometry = GetGeometry(source.spline);
            if (!Intersects(minimum, maximum, geometry.minimum, geometry.maximum))
                continue;
            const bool road = source.spline->mode == Vans::VansPcgSplineSurfaceMode::RoadDecal;
            const size_t stride = road ? sizeof(VansBasePBRParam) : sizeof(VansCustomMaterialPayload);
            if (!MaterialBytes(road ? materials.pbr : materials.custom, source.materialIndex, stride))
                continue;

            int32_t normalDotBits;
            static_assert(sizeof(normalDotBits) == sizeof(source.minimumDot));
            std::memcpy(&normalDotBits, &source.minimumDot, sizeof(normalDotBits));
            const glm::ivec4 payload(source.materialIndex, road ? 1 : 0, normalDotBits, 0);
            const size_t firstTriangle = result.triangles.size();
            for (const auto& triangle : geometry.triangles)
            {
                if (!Intersects(minimum, maximum, triangle.minimum, triangle.maximum))
                    continue;
                result.triangles.push_back({triangle.projection, glm::vec4(geometry.fadeRange, 0.0f), payload});
                result.boundsMinimum = glm::min(result.boundsMinimum, triangle.volumeMinimum);
                result.boundsMaximum = glm::max(result.boundsMaximum, triangle.volumeMaximum);
            }
            if (result.triangles.size() != firstTriangle)
                ++result.contributorCount;
        }
        if (!result.triangles.empty())
        {
            result.boundsMinimum.x = std::max(result.boundsMinimum.x, minimum.x);
            result.boundsMinimum.z = std::max(result.boundsMinimum.z, minimum.y);
            result.boundsMaximum.x = std::min(result.boundsMaximum.x, maximum.x);
            result.boundsMaximum.z = std::min(result.boundsMaximum.z, maximum.y);
        }
        return result;
    }

    void VansTerrainRvtDecals::BuildFeedbackCoverage(float terrainSize, uint32_t baseAxis,
        const std::vector<VansProjectedSplineDecalSource>& sources, const VansRenderMaterialFrameData& materials,
        uint64_t signature)
    {
        m_FeedbackBaseAxis = baseAxis;
        m_FeedbackCoverageSignature = signature;
        ++m_FeedbackCoverageGeneration;
        const uint32_t root = RootMip(baseAxis);
        const uint32_t bits = CoverageIndex(baseAxis, {root, 0, 0}) + 1;
        m_FeedbackCoverage.assign((bits + 31) / 32, 0u);
        const float limit = terrainSize * 0.5f;
        const float side = terrainSize / static_cast<float>(baseAxis);

        for (const auto& source : sources)
        {
            const bool road = source.spline->mode == Vans::VansPcgSplineSurfaceMode::RoadDecal;
            const size_t stride = road ? sizeof(VansBasePBRParam) : sizeof(VansCustomMaterialPayload);
            if (!MaterialBytes(road ? materials.pbr : materials.custom, source.materialIndex, stride))
                continue;

            for (const auto& triangle : GetGeometry(source.spline).triangles)
            {
                if (!Intersects(glm::vec2(-limit), glm::vec2(limit), triangle.minimum, triangle.maximum))
                    continue;
                const uint32_t minX = PageCell(triangle.minimum.x, terrainSize, baseAxis);
                const uint32_t minZ = PageCell(triangle.minimum.y, terrainSize, baseAxis);
                const uint32_t maxX = PageCell(triangle.maximum.x, terrainSize, baseAxis);
                const uint32_t maxZ = PageCell(triangle.maximum.y, terrainSize, baseAxis);

                // A square overlaps the strip triangle if it reaches all three
                // inward-facing half-planes and their XZ bounds overlap.
                const auto& projection = triangle.projection;
                const glm::vec2 origin = XZ(glm::vec3(projection.originDepth));
                const glm::vec2 e1 = XZ(glm::vec3(projection.edge1Uv2X));
                const glm::vec2 e2 = XZ(glm::vec3(projection.edge2Uv2Y));
                const float winding = e1.x * e2.y > e1.y * e2.x ? 1.0f : -1.0f;
                const auto halfPlane = [&](glm::vec2 vertex, glm::vec2 edge)
                {
                    const glm::vec2 inward = winding * glm::vec2(-edge.y, edge.x);
                    const float reach = glm::dot(glm::abs(inward), glm::vec2(side * 0.5f + BoundsInset));
                    return glm::vec3(inward, glm::dot(inward, vertex) - reach);
                };
                const std::array planes{halfPlane(origin, e1),
                    halfPlane(origin + e1, e2 - e1), halfPlane(origin + e2, -e2)};
                for (uint32_t z = minZ; z <= maxZ; ++z)
                    for (uint32_t x = minX; x <= maxX; ++x)
                    {
                        const glm::vec2 center = (glm::vec2(x, z) + 0.5f) * side - limit;
                        if (std::any_of(planes.begin(), planes.end(), [&](const glm::vec3& plane)
                        {
                            return glm::dot(glm::vec2(plane), center) < plane.z;
                        }))
                            continue;
                        TerrainRvtPageInfo page{0, x, z};
                        for (; page.mip <= root; page = ParentAtMip(page, page.mip + 1))
                        {
                            const uint32_t index = CoverageIndex(baseAxis, page);
                            const uint32_t mask = 1u << (index & 31u);
                            auto& word = m_FeedbackCoverage[index >> 5u];
                            if (word & mask)
                                break;
                            word |= mask;
                        }
                    }
            }
        }
    }

    void VansTerrainRvtDecals::SelectFeedbackPages(Frame& frame, float terrainSize,
        const std::vector<VansTerrainRvtRequest>& feedback,
        const std::vector<VansProjectedSplineDecalSource>& sources, const VansRenderMaterialFrameData& materials)
    {
        VANS_PROFILE_SCOPE("Terrain RVT::PcgRequests", Vans::ProfileCategory::RenderPrepare);
        struct WeightedPage
        {
            TerrainRvtPageInfo address;
            uint64_t pixels;
            uint64_t score = 0;
        };
        const uint32_t baseAxis = frame.baseAxis;
        const uint32_t root = RootMip(baseAxis);
        frame.demand.clear();
        std::vector<WeightedPage> demand;
        demand.reserve(feedback.size());
        for (const auto& request : feedback)
        {
            if (request.mip > root || !request.pixels)
                continue;
            const uint32_t axis = baseAxis >> request.mip;
            if (request.x >= axis || request.z >= axis)
                continue;
            const TerrainRvtPageInfo address{request.mip, request.x, request.z};
            const uint32_t index = CoverageIndex(baseAxis, address);
            if (m_FeedbackCoverage[index >> 5u] & (1u << (index & 31u)))
                demand.push_back({address, request.pixels});
        }

        using WeightedPages = std::unordered_map<uint32_t, WeightedPage>;
        const auto add = [](WeightedPages& list, const TerrainRvtPageInfo& page, uint64_t pixels)
        {
            auto [entry, inserted] = list.try_emplace(PageKey(page), WeightedPage{page, pixels});
            if (!inserted)
                entry->second.pixels += pixels;
        };
        WeightedPages measured;
        for (const auto& request : demand)
            add(measured, request.address, request.pixels);
        frame.demand.reserve(measured.size());
        for (const auto& item : measured)
        {
            auto page = item.second.address;
            page.demandPixels = static_cast<uint32_t>(std::min<uint64_t>(item.second.pixels, UINT32_MAX));
            frame.demand.push_back(page);
        }
        std::unordered_set<uint32_t> residentKeys;
        for (const auto& physical : m_Pages)
            if (physical.ready && physical.baseAxis == baseAxis)
                residentKeys.insert(PageKey(physical.address));
        const auto ordered = [&](const WeightedPages& pages, size_t limit)
        {
            std::vector<WeightedPage> result;
            result.reserve(pages.size());
            for (const auto& item : pages)
            {
                auto page = item.second;
                const bool resident = residentKeys.count(PageKey(page.address)) != 0;
                // Keep marginal GPU sample-count changes from evicting a page
                // every temporal-jitter cycle. Larger visible demand still wins.
                page.score = page.pixels * (resident ? 9u : 8u);
                result.push_back(page);
            }
            const auto count = std::min(result.size(), limit);
            std::partial_sort(result.begin(), result.begin() + count, result.end(), [](const auto& a, const auto& b)
            {
                if (a.score != b.score)
                    return a.score > b.score;
                if (a.pixels != b.pixels)
                    return a.pixels > b.pixels;
                if (a.address.mip != b.address.mip)
                    return a.address.mip > b.address.mip;
                return PageKey(a.address) < PageKey(b.address);
            });
            result.resize(count);
            return result;
        };
        // One invariant domain root guarantees an addressable fallback. Every
        // other slot competes on actual GPU filter-pair benefit; synthesizing
        // overlapping coarse ancestors would spend that budget repeatedly.
        std::vector<WeightedPage> coverage;
        if (!measured.empty())
            coverage.push_back({{root, 0, 0}, 0});
        std::unordered_set<uint32_t> selected;
        selected.reserve(PCG_RVT_DECAL_CAPACITY);
        for (const auto& page : coverage)
            selected.insert(PageKey(page.address));
        WeightedPages refinement;
        for (const auto& item : measured)
            if (!selected.count(item.first))
                refinement.emplace(item);
        std::vector<WeightedPage> detail;
        detail.reserve(PCG_RVT_DECAL_CAPACITY - coverage.size());
        if (refinement.size() + coverage.size() <= PCG_RVT_DECAL_CAPACITY)
        {
            // A sufficiently large pool preserves every GPU request. Build
            // coarser pages first so newly ready detail has a sampling parent.
            detail = ordered(refinement, refinement.size());
            std::stable_sort(detail.begin(), detail.end(), [](const auto& a, const auto& b)
            {
                return a.address.mip > b.address.mip;
            });
        }
        else
        {
            // Derive a floor-admission score from the GPU floor/ceil counts so
            // a common ceil does not outrank its useful detail. Occupancy can
            // omit one half of a pair; clamp those boundary discrepancies.
            // This score orders GPU addresses; it never predicts visible pages.
            std::vector<WeightedPage> byMip;
            byMip.reserve(measured.size());
            for (const auto& item : measured)
                byMip.push_back(item.second);
            std::sort(byMip.begin(), byMip.end(), [](const auto& a, const auto& b)
            {
                return a.address.mip < b.address.mip;
            });
            std::unordered_map<uint32_t, uint64_t> ceilPixels;
            WeightedPages floorDemand;
            for (const auto& page : byMip)
            {
                const uint32_t key = PageKey(page.address);
                const auto inherited = ceilPixels.find(key);
                const uint64_t ceilCount = inherited == ceilPixels.end() ? 0 : inherited->second;
                if (page.pixels <= ceilCount)
                    continue;
                const uint64_t floorCount = page.pixels - ceilCount;
                floorDemand.emplace(key, WeightedPage{page.address, floorCount});
                if (page.address.mip < root)
                    ceilPixels[PageKey(ParentAtMip(page.address, page.address.mip + 1))] += floorCount;
            }
            const auto selectPair = [&](const WeightedPage& page)
            {
                const uint32_t key = PageKey(page.address);
                const bool pageSelected = selected.count(key) != 0;
                const auto parentAddress = ParentAtMip(page.address, std::min(root, page.address.mip + 1));
                const uint32_t parentKey = PageKey(parentAddress);
                const bool parentSelected = selected.count(parentKey) != 0;
                if (pageSelected && parentSelected)
                    return;
                const auto parent = measured.find(parentKey);
                // Never invent a new detail request from CPU position or an
                // unmeasured intermediate mip. Coverage is the only fallback.
                if (!parentSelected && parent == measured.end())
                    return;
                const size_t cost = (!pageSelected ? 1 : 0) + (!parentSelected && parentKey != key ? 1 : 0);
                if (selected.size() + cost > PCG_RVT_DECAL_CAPACITY)
                    return;
                if (!parentSelected && parentKey != key)
                {
                    selected.insert(parentKey);
                    detail.push_back(parent->second);
                }
                if (!pageSelected)
                {
                    selected.insert(key);
                    detail.push_back(page);
                }
            };
            std::vector<WeightedPage> candidates;
            std::vector<VansTerrainRvtPairDemand> pairs;
            for (const auto& page : ordered(floorDemand, floorDemand.size()))
            {
                const auto parent = ParentAtMip(page.address, std::min(root, page.address.mip + 1));
                const uint32_t parentKey = PageKey(parent);
                if (!selected.count(parentKey) && !measured.count(parentKey))
                    continue;
                candidates.push_back(page);
                pairs.push_back({PageKey(page.address), parentKey, page.score, page.pixels, page.address.mip});
            }
            std::vector<uint32_t> coverageKeys(selected.begin(), selected.end());
            for (const auto index : VansSelectTerrainRvtPairs(pairs, coverageKeys, PCG_RVT_DECAL_CAPACITY))
                selectPair(candidates[index]);
        }
        size_t detailIndex = 0, coverageIndex = 0;
        while (detailIndex < detail.size() || coverageIndex < coverage.size())
        {
            if (coverageIndex < coverage.size() &&
                (detailIndex == detail.size() || frame.requested.size() % BuildBudget == 0))
                frame.requested.push_back(coverage[coverageIndex++].address);
            else
                frame.requested.push_back(detail[detailIndex++].address);
        }

        for (auto plan = m_Plans.begin(); plan != m_Plans.end();)
        {
            if (std::none_of(frame.requested.begin(), frame.requested.end(), [&](const auto& page) {
                return PageKey(page) == plan->first;
            }))
                plan = m_Plans.erase(plan);
            else
                ++plan;
        }
        for (auto& page : frame.requested)
        {
            auto [plan, inserted] = m_Plans.try_emplace(PageKey(page));
            if (inserted)
                plan->second = PlanPage(page, terrainSize, baseAxis, sources, materials);
            page.contributorCount = plan->second.contributorCount;
        }
        frame.requested.erase(std::remove_if(frame.requested.begin(), frame.requested.end(),
            [](const auto& page) { return page.contributorCount == 0; }), frame.requested.end());
    }

    VansTerrainRvtDecals::RecordResult VansTerrainRvtDecals::Record(VansVKCommandBuffer& command, uint32_t slot, float terrainSize,
        uint32_t baseAxis,VkDescriptorSetLayout globalLayout,VkDescriptorSet globalSet,
        VkDescriptorSetLayout terrainLayout,VkDescriptorSet terrainSet,VkDescriptorSet decalSet,
        std::vector<VansProjectedSplineDecalSource> sources,
        const VansRenderMaterialFrameData& materials,const VansRenderViewSnapshot& view,
        const glm::mat4& viewProjection,bool invalidateHeights,
        const std::vector<VansTerrainRvtRequest>& feedback)
    {
        if (slot >= m_FrameSlots)
            return RecordResult::Unavailable;
        auto& frame = m_Frames[slot];
        m_RecordedPages.clear();
        m_TransitionRecorded = false;
        // This resource slot has retired. Keep other slots pinned even when
        // their graphs failed after a graphics submission.
        frame.used.fill(false);
        frame.pages.clear();
        frame.requested.clear();
        frame.demand.clear();
        frame.baseAxis = baseAxis <= TERRAIN_RVT_MAX_BASE_AXIS
            ? std::min(baseAxis * DetailAxisScale, PCG_RVT_DECAL_MAX_AXIS) : 0;
        frame.evicted = 0;
        frame.resolveUv = {0.0f, 0.0f, 1.0f, 1.0f};
        if (invalidateHeights || materials.materialTextureBindingsChanged)
            for (auto& page : m_Pages)
                page.ready = false;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        baseAxis = frame.baseAxis;
        if (!baseAxis || sources.empty() || !std::isfinite(terrainSize) || terrainSize <= 0.0f ||
            !view.viewportWidth || !view.viewportHeight || !materials.prepared ||
            !AllocatePool(globalLayout, terrainLayout))
        {
            if (m_FeedbackBaseAxis)
            {
                m_FeedbackBaseAxis = 0;
                m_FeedbackCoverage.clear();
                ++m_FeedbackCoverageGeneration;
            }
            return !baseAxis || sources.empty() ? RecordResult::Ready : RecordResult::Unavailable;
        }
        std::stable_sort(sources.begin(), sources.end(), [](const auto& a, const auto& b) {
            return a.priority < b.priority;
        });
        std::unordered_set<const Vans::VansPcgSplineSurface*> present;
        uint64_t signature = Vans::VANS_FNV1A64_OFFSET_BASIS;
        const auto append = [&](const auto& value) {
            signature = Vans::ContinueMemoryFnv1a64(signature, &value, sizeof(value));
        };
        append(terrainSize);
        append(baseAxis);
        uint64_t coverageSignature = signature;
        for (const auto& source : sources)
        {
            present.insert(source.spline.get());
            append(source.spline->fingerprint);
            append(source.materialIndex);
            append(source.priority);
            append(source.minimumDot);
            const bool road = source.spline->mode == Vans::VansPcgSplineSurfaceMode::RoadDecal;
            const size_t stride = road ? sizeof(VansBasePBRParam) : sizeof(VansCustomMaterialPayload);
            const auto* material = MaterialBytes(road ? materials.pbr : materials.custom, source.materialIndex, stride);
            if (material)
            {
                signature = Vans::ContinueMemoryFnv1a64(signature, material, stride);
                coverageSignature = Vans::ContinueMemoryFnv1a64(coverageSignature,
                    &source.spline->fingerprint, sizeof(source.spline->fingerprint));
            }
        }
        for (auto i = m_Geometry.begin(); i != m_Geometry.end();)
        {
            if (!present.count(i->first))
                i = m_Geometry.erase(i);
            else
                ++i;
        }
        if (signature != m_PlanSignature)
        {
            m_Plans.clear();
            m_PlanSignature = signature;
            for (auto& page : m_Pages)
                page.ready = false;
        }

        if (m_FeedbackBaseAxis != baseAxis || coverageSignature != m_FeedbackCoverageSignature)
        {
            BuildFeedbackCoverage(terrainSize, baseAxis, sources, materials, coverageSignature);
            // The supplied demand belongs to the previous coverage generation.
            return RecordResult::Ready;
        }

        SelectFeedbackPages(frame, terrainSize, feedback, sources, materials);
        if (frame.requested.empty())
            return RecordResult::Ready;
        if (!EnsureBuffer(frame.route, sizeof(RouteTable)))
            return RecordResult::Unavailable;

        const uint64_t frameIndex = m_Device.GetFrameRecordingSerial();
        RouteTable table;
        table.entries.fill(glm::uvec2(0u));
        table.domain.x = terrainSize;
        table.domain.y = 1.0f / std::max(1.0f,
            std::abs(view.projection[1][1]) * view.viewportHeight * 0.5f);
        table.config.x = baseAxis;
        std::vector<const TerrainRvtPageInfo*> misses;
        std::vector<BakeTriangle> work;
        std::vector<BakePage> builds;
        std::array<PhysicalPage, BuildBudget> replacements{};
        // Pin every current hit before allocating any misses.
        for (const auto& address : frame.requested)
        {
            const auto& plan = m_Plans.at(PageKey(address));
            const auto match = std::find_if(m_Pages.begin(), m_Pages.end(), [&](const auto& page) {
                return page.ready && page.baseAxis == baseAxis &&
                    SameAddress(page.address, address);
            });
            if (match == m_Pages.end())
            {
                misses.push_back(&address);
                continue;
            }

            const auto physical = static_cast<uint32_t>(match - m_Pages.begin());
            const uint32_t key = PageKey(address);
            uint32_t bucket = RouteBucket(key);
            while (table.entries[bucket].x != 0)
                bucket = (bucket + 1) & (PCG_RVT_DECAL_ROUTE_CAPACITY - 1);
            table.entries[bucket] = glm::uvec2(key, physical + 1);
            table.pages[physical] = plan.recipe;
            const uint64_t age = frameIndex >= match->bakedAt ? frameIndex - match->bakedAt : 0;
            table.pages[physical].world.w = std::min(static_cast<float>(age) / DetailFadeFrames, 1.0f);
            table.config.y |= 1u << address.mip;
            match->lastUsed = frameIndex;
            frame.used[physical] = true;
            frame.pages.push_back(address);
        }

        for (const auto* address : misses)
        {
            if (builds.size() >= BuildBudget)
                break;
            uint32_t physical = PCG_RVT_DECAL_CAPACITY;
            for (uint32_t i = 0; i < m_Pages.size(); ++i)
            {
                const bool pinned = std::any_of(m_Frames.begin(), m_Frames.begin() + m_FrameSlots,
                    [&](const auto& usedFrame) { return usedFrame.used[i]; });
                const bool recording = std::find(m_RecordedPages.begin(), m_RecordedPages.end(), i) != m_RecordedPages.end();
                if (pinned || recording)
                    continue;
                if (!m_Pages[i].ready)
                {
                    physical = i;
                    break;
                }
                if (physical == PCG_RVT_DECAL_CAPACITY || m_Pages[i].lastUsed < m_Pages[physical].lastUsed)
                    physical = i;
            }
            if (physical == PCG_RVT_DECAL_CAPACITY)
                break;

            const auto& plan = m_Plans.at(PageKey(*address));
            replacements[builds.size()] = {*address, frameIndex, frameIndex, baseAxis, plan.contributorCount, false};
            builds.push_back({plan.recipe.world, glm::uvec4(static_cast<uint32_t>(work.size()),
                static_cast<uint32_t>(plan.triangles.size()), physical, 0u)});
            work.insert(work.end(), plan.triangles.begin(), plan.triangles.end());
            m_RecordedPages.push_back(physical);
        }

        if (!builds.empty())
        {
            if (!EnsureBuffer(frame.work,work.size()*sizeof(BakeTriangle)))
            {
                m_RecordedPages.clear();
                return RecordResult::Unavailable;
            }
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Terrain RVT PCG Bake");
            frame.work.UpdateMapped(work.data(),0,work.size()*sizeof(BakeTriangle));
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteBufferDescriptor(m_BakeSets[slot],1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{frame.work.GetNativeBuffer(),0,frame.work.GetBufferSize()}});
            descriptors->CommitDescriptorUpdates();
            if (!m_AtlasReady)
            {
                m_Atlas.SetImageMemoryBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    {m_Atlas.GetImage(), VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
                command.ClearColorImage(m_Atlas, VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{});
            }
            m_Atlas.SetImageMemoryBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                {m_Atlas.GetImage(), VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
            m_TransitionRecorded = true;
            constexpr uint32_t groups = (PCG_RVT_DECAL_PAGE_EXTENT+7)/8;
            const std::vector<VkDescriptorSet> sets{globalSet,terrainSet,m_BakeSets[slot]};
            for (size_t i = 0; i < builds.size(); ++i)
            {
                const auto& build = builds[i];
                auto& page = m_Pages[build.job.z];
                if (page.ready)
                    ++frame.evicted;
                page = replacements[i];
                command.DispatchCompute(*m_Bake,groups,groups,1,sets,&build,sizeof(build));
            }
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            VkPipelineStageFlags producingStages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
            if (!m_AtlasReady)
            {
                producingStages |= VK_PIPELINE_STAGE_TRANSFER_BIT;
                ready.srcAccessMask |= VK_ACCESS_TRANSFER_WRITE_BIT;
            }
            command.PipelineBarrier(producingStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {ready}, {}, {});
        }
        else
            m_RecordedPages.clear();

        if (!frame.pages.empty())
        {
            // Include geometry crossing an unjittered clip edge.
            glm::mat4 conservativeViewProjection = viewProjection;
            const glm::vec2 viewportSize(view.viewportWidth,view.viewportHeight);
            const glm::vec2 expand = viewportSize / (viewportSize + 2.0f * ResolvePixelPadding);
            for (int column = 0; column < 4; ++column)
            {
                conservativeViewProjection[column][0] *= expand.x;
                conservativeViewProjection[column][1] *= expand.y;
            }
            const VansRenderClipFrustum frustum(conservativeViewProjection);
            glm::vec2 uvMin(1.0f), uvMax(0.0f);
            bool projectedAny = false;
            bool projectable = true;
            for (const auto& page : frame.pages)
            {
                const auto& plan = m_Plans.at(PageKey(page));
                const float texel = plan.recipe.world.z;
                const glm::vec3 padding(texel, 0.01f, texel);
                const glm::vec3 low = plan.boundsMinimum - padding;
                const glm::vec3 high = plan.boundsMaximum + padding;
                if (!frustum.IntersectsAABB(low,high))
                    continue;
                VansProjectedBounds projected;
                if (!ProjectRenderBoundsToScreen(MakeRenderBoundsFromLocalAABB(low,high,glm::mat4(1.0f)),
                    view.view,view.projection,viewportSize,view.nearClip,projected))
                {
                    // A clipped or unprojectable box cannot narrow the resolve.
                    projectable = false;
                    break;
                }
                uvMin = glm::min(uvMin,projected.uvMin);
                uvMax = glm::max(uvMax,projected.uvMax);
                projectedAny = true;
            }
            if (projectable && projectedAny)
                frame.resolveUv = glm::vec4(uvMin,uvMax);
            frame.route.UpdateMapped(&table, 0, sizeof(table));
            WriteDescriptorBindings(frame,decalSet);
        }
        return RecordResult::Ready;
    }

    void VansTerrainRvtDecals::FinishFrame(bool accepted)
    {
        for (uint32_t slot : m_RecordedPages)
            m_Pages[slot].ready = accepted;
        m_RecordedPages.clear();
        if (m_TransitionRecorded)
        {
            if (accepted)
                m_AtlasReady = true;
            else if (!m_AtlasReady)
                m_Atlas.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
        }
        m_TransitionRecorded = false;
    }

    bool VansTerrainRvtDecals::HasRoutes(uint32_t slot) const
    {
        return slot < m_FrameSlots && !m_Frames[slot].pages.empty();
    }

    VansVKGraphicsPipeline* VansTerrainRvtDecals::EnsureResolvePipeline(VansVKCommandBuffer& command,
        GlobalStateData& state, VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout decalLayout) const
    {
        if (!m_Resolve)
            return nullptr;
        state.vertexInputAttributeDescriptions = nullptr;
        state.vertexInputBindingDescriptions = nullptr;
        return command.EnsureGraphicsShader(*m_Resolve, state, {globalLayout, decalLayout});
    }

    bool VansTerrainRvtDecals::PrepareResolve(VansVKCommandBuffer& command, GlobalStateData state,
        const VansRenderPassRuntimeInfo& pass, VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout decalLayout) const
    {
        state.currentRenderPass = pass.renderPass;
        state.currentSubpass = pass.subpass;
        state.viewport = pass.viewport;
        state.scissor = pass.scissor;
        return EnsureResolvePipeline(command, state, globalLayout, decalLayout) != nullptr;
    }

    void VansTerrainRvtDecals::DrawResolve(VansVKCommandBuffer& command, uint32_t slot, GlobalStateData state,
        VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout decalLayout,
        VkDescriptorSet globalSet, VkDescriptorSet decalSet) const
    {
        VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Terrain RVT PCG Resolve");
        auto* pipeline = EnsureResolvePipeline(command, state, globalLayout, decalLayout);
        if (!pipeline)
            throw std::runtime_error("Terrain RVT decal resolve pipeline is unavailable.");
        command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_Resolve, 0, {globalSet, decalSet}, {});
        command.BindGraphicsPipeline(*pipeline);
        const auto resolve = ResolveScissor(slot, state.viewport, state.scissor);
        const bool narrower = resolve.offset.x != state.scissor.offset.x || resolve.offset.y != state.scissor.offset.y ||
            resolve.extent.width != state.scissor.extent.width || resolve.extent.height != state.scissor.extent.height;
        if (narrower)
            command.SetScissor(0, {resolve});
        command.Draw(3, 1, 0, 0);
        if (narrower)
            command.SetScissor(0, {state.scissor});
    }

    VkRect2D VansTerrainRvtDecals::ResolveScissor(uint32_t slot, const VkViewport& viewport,
        const VkRect2D& passScissor) const
    {
        const auto uv = m_Frames.at(slot).resolveUv;
        if (uv == glm::vec4(0.0f,0.0f,1.0f,1.0f))
            return passScissor;

        const glm::vec2 viewportOrigin(viewport.x,viewport.y+std::min(0.0f,viewport.height));
        const glm::vec2 viewportSize(viewport.width,std::abs(viewport.height));
        const glm::vec2 uvMin(uv.x,viewport.height < 0.0f ? uv.y : 1.0f-uv.w);
        const glm::vec2 uvMax(uv.z,viewport.height < 0.0f ? uv.w : 1.0f-uv.y);
        const glm::vec2 passMin(passScissor.offset.x,passScissor.offset.y);
        const glm::vec2 passMax = passMin + glm::vec2(passScissor.extent.width,passScissor.extent.height);
        const glm::vec2 low = glm::max(passMin,
            glm::floor(viewportOrigin+uvMin*viewportSize-ResolvePixelPadding));
        const glm::vec2 high = glm::min(passMax,
            glm::ceil(viewportOrigin+uvMax*viewportSize+ResolvePixelPadding));
        if (glm::any(glm::lessThanEqual(high,low)))
            return passScissor;
        return {{static_cast<int32_t>(low.x),static_cast<int32_t>(low.y)},
            {static_cast<uint32_t>(high.x-low.x),static_cast<uint32_t>(high.y-low.y)}};
    }

    void VansTerrainRvtDecals::AppendDiagnostics(TerrainRvtDiagnostics& diagnostics,uint32_t slot) const
    {
        diagnostics.allocatedBytes += m_Atlas.GetAllocationSize();
        for (uint32_t frameSlot = 0; frameSlot < m_FrameSlots; ++frameSlot)
        {
            const auto& frame = m_Frames[frameSlot];
            diagnostics.allocatedBytes += frame.route.GetAllocationSize() + frame.work.GetAllocationSize();
        }
        if (slot >= m_FrameSlots)
            return;
        const auto& frame = m_Frames[slot];
        if (!frame.baseAxis)
            return;
        diagnostics.decalBasePagesPerAxis = frame.baseAxis;
        for (uint32_t axis = frame.baseAxis; axis != 0; axis >>= 1)
            ++diagnostics.decalMipCount;
        diagnostics.decalCapacity = PCG_RVT_DECAL_CAPACITY;
        diagnostics.decalPageExtent = PCG_RVT_DECAL_PAGE_EXTENT;
        diagnostics.decalAtlasColumns = PCG_RVT_DECAL_ATLAS_COLUMNS;
        diagnostics.decalEvicted = frame.evicted;

        std::unordered_map<uint32_t, const TerrainRvtPageInfo*> demandByKey;
        demandByKey.reserve(frame.demand.size());
        for (const auto& request : frame.demand)
            demandByKey.emplace(PageKey(request), &request);
        std::unordered_set<uint32_t> residentKeys;
        for (uint32_t i = 0; i < m_Pages.size(); ++i)
        {
            const auto& page = m_Pages[i];
            if (!page.ready || page.baseAxis != frame.baseAxis)
                continue;
            auto info = page.address;
            info.physicalSlot = i;
            info.state = TerrainRvtPageState::Ready;
            const uint32_t key = PageKey(info);
            const auto demand = demandByKey.find(key);
            info.requested = demand != demandByKey.end();
            info.demandPixels = info.requested ? demand->second->demandPixels : 0;
            info.mapped = frame.used[i];
            info.contributorCount = page.contributorCount;
            residentKeys.insert(key);
            diagnostics.decalPages.push_back(info);
        }
        for (auto request : frame.demand)
        {
            const uint32_t key = PageKey(request);
            if (residentKeys.count(key))
                continue;
            request.state = TerrainRvtPageState::Queued;
            request.requested = true;
            request.physicalSlot = UINT32_MAX;
            const auto plan = m_Plans.find(key);
            if (plan != m_Plans.end())
                request.contributorCount = plan->second.contributorCount;
            diagnostics.decalPages.push_back(request);
        }
    }
}
