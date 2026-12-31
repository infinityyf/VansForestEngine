#include "VansPathTracer.h"
#include "VansPathGrassBuild.h"
#include "VansPathFrameGeometry.h"
#include "VansPathSkinRange.h"
#include "VansPathPrimary.h"
#include "../VansRenderDiagnostics.h"
#include "VansPathDenoiser.h"
#include "VansPathNRC.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansMesh.h"
#include "../RayTracingCore/VansRayTracingBuild.h"
#include "../VulkanCore/VansRenderGraphVulkanSync.h"
#include "../VansScene.h"
#include "../AtmosphereCore/VansNearMediaSystem.h"
#include "../WeatherCore/VansRainRenderSystem.h"
#include "../Decal/VansTerrainRvtDecals.h"
#include "../TerrainCore/VansTerrain.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../VegetationCore/VansVegetationSystem.h"
#include "../Animation/VansAnimationRenderBinding.h"
#include "../Animation/VansClothRenderBinding.h"
#include <deque>
#include "../VansRenderNode.h"
#include "../VansShaderManager.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansCameraFrameData.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include "VansPathTracingLights.h"
#include "VansPathTracingReGIR.h"
#include "../../../../EngineAssets/Shaders/PathTracing/PathTracingDI.h"
#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace VansGraphics
{
namespace
{
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
constexpr auto PTFrameBytes = sizeof(PTFrameGPU) + PT_MAX_MEDIA * sizeof(VansWorldFogVolume);
static_assert(PTFrameBytes <= 16384);
// 三个 64 层的体积段后面依次排布深度上限和逐像素命中。全部以 uint2 为单位。
constexpr VkDeviceSize FrontStorage(VkDeviceSize volume, VkDeviceSize pixels,
    VkDeviceSize available, VkDeviceSize storageRange)
{
    if (!volume || volume >= storageRange || !pixels) return 0;
    const auto remaining = std::min(available,storageRange-volume);
    const auto limits = volume/(64*3);
    constexpr auto stride = PT_FRONT_WORDS*sizeof(glm::uvec2);
    if (remaining<=limits || pixels>(remaining-limits)/stride) return 0;
    return limits+pixels*stride;
}
static_assert(FrontStorage(22118400,1280*720,95961600,118080000)==95961600);
static_assert(FrontStorage(22118400,1280*720,95961599,134217728)==0);
static_assert(FrontStorage(22118400,1280*720,95961600,118079999)==0);
void CheckFog(const std::shared_ptr<const VansWorldFogFrame>& fog)
{
    if (fog && fog->unsupported) throw std::runtime_error(fog->unsupported);
    Require(!fog || fog->volumes.size() <= PT_MAX_MEDIA, "Too many path tracing fog volumes");
}
bool UsesMotion(const VansPathTracingRealtime& c)
{ return c.maxHistoryFrames || c.denoiser != VansPathDenoiser::Off; }
VkDescriptorBufferInfo BufferInfo(const VansVKBuffer& buffer)
{ return {buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()}; }
}

struct VansPathTracer::State
{
    VansVKDevice* device = nullptr;
    VansScene* scene = nullptr;
    VansPathTracingConfig config;
    const char* nrcFailure = nullptr;
    const char* sharcFailure = nullptr;
    struct SharcFrame { glm::vec4 cameraScale; glm::uvec4 counts; };
    static_assert(sizeof(SharcFrame)==32);
    struct Sharc
    {
        static constexpr unsigned stride[3] = {8,16,16};
        VansVKBuffer buffers[4]; // keys, accumulation, resolved, statistics
        std::unique_ptr<VansComputeShader> update, resolve;
        unsigned entries = 0;
    };
    std::unique_ptr<Sharc> sharc;
    std::uint64_t geometryRevision = 0, vegetationRevision = 0;
    const VansVegetationCollection* vegetation = nullptr;
    VkExtent2D extent{};
    std::unique_ptr<VansComputeShader> shader, lightPower;
    std::unordered_map<std::string,std::unique_ptr<VansGraphicsShader>> particlePrograms;
    struct LocalSampling
    {
        explicit LocalSampling(const VansPathTracingRealtime& c)
            : grid(c.cellSizeMeters,c.coverageRadiusMeters,c.lightsPerCell,c.buildCandidates) {}
        PTReGIRGrid grid;
        std::unique_ptr<PTDenoiser> relax;
        std::array<std::unique_ptr<VansTexture>,4> guides;
        VansPathGuideLayouts guideLayouts;
        std::array<std::unique_ptr<VansTexture>,2> lighting;
        bool exportLighting = false;
        std::unique_ptr<PTNrc> nrc;
        VansVKBuffer lobeShare;
        VansVKBuffer cameraVolume;
        unsigned volumeTile = 0;
        std::unique_ptr<VansComputeShader> build, volumeShader;
        std::unique_ptr<VansComputeShader> frontIntegrator;
        struct Frame { VansVKBuffer parameters, volumes, proposals, reuse, neural; };
        std::array<Frame,VansCommandRecordingConfig::MaximumFramesInFlight> frames;
        // The graphics queue orders successive dispatches. Publication follows submission,
        // independently of how many CPU frame slots the project uses.
        VansVKBuffer history[2], replay[2];
        unsigned previous = 0;
        glm::vec4 acceptedCamera{}, pendingCamera{};
        std::vector<glm::ivec2> remap;
        std::vector<PTLightGPU> lightUpload;
    };
    std::unique_ptr<LocalSampling> localSampling;
    std::unique_ptr<VansPathPrimary> primary;
    std::unique_ptr<VansPathGBuffer> sharedPrimary;
    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    std::vector<VkDescriptorSet> sets;
    VansVKBuffer meshLayouts, emitters, accumulation;
    std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> instances;
    std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> parameters, lights, lightCdf;
    std::shared_ptr<VansVKBindlessTextureTable> textures;
    std::array<std::shared_ptr<VansVKBindlessTextureTable::Replica>, VansCommandRecordingConfig::MaximumFramesInFlight> replicas;
    std::unique_ptr<VansTexture> normalDepth, albedoRoughness;
    std::vector<PTInstanceGPU> instanceData;
    std::vector<std::size_t> movingSurfaces;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> transformInstances;
    VansRenderPublishedArray<VansRenderTransformFrameData> acceptedTransforms;
    // Borrow the static TLAS until the first transform change. Never refit GI's TLAS.
    std::array<VansRayTracingTopLevel, VansCommandRecordingConfig::MaximumFramesInFlight> moving;
    VansPathFrameGeometry projection;
    std::uint32_t recordedSlot = 0;
    void DiscardProjection()
    {
        historyValid = false;
        // A failed frame may already have changed CPU rows and one host buffer.
        // Force the next snapshot to visit all pages, even when it returns to A.
        acceptedTransforms = {};
        acceptedPoses = {};
        if (localSampling) localSampling->guideLayouts.Resolve(localSampling->guides, false);
        projection.Discard();
    }
    std::uint32_t emitterCount = 0;
    std::uint64_t fixedBytes = 0;
    std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> powerReady{};
    PTLightTable acceptedLights;
    std::shared_ptr<const VansWorldFogFrame> acceptedFog, pendingFog;
    std::array<std::shared_ptr<const VansWorldFogFrame>,VansCommandRecordingConfig::MaximumFramesInFlight> uploadedFog;
    std::uint64_t acceptedTextureRevision = 0, acceptedContentRevision = 0;
    glm::mat4 acceptedViewProjection{};
    std::shared_ptr<const std::vector<std::uint8_t>> acceptedMaterials;
    std::uint64_t acceptedSceneEpoch = 0, acceptedSky = 0;
    float acceptedSkyScale = 0.f, pendingSkyScale = 0.f;
    VansPathTracingSamplingStatus stats;
    std::uint64_t sampleSequence = 0;
    bool historyValid = false, recorded = false;
    std::uint32_t pendingSamples = 0;
    std::uint32_t pendingFrameSpp = 0;
    PTLightTable pendingLights;
    glm::mat4 pendingViewProjection{};
    std::shared_ptr<const std::vector<std::uint8_t>> pendingMaterials;
    std::uint64_t pendingSceneEpoch = 0, pendingSky = 0;
    VansRenderPublishedArray<VansRenderTransformFrameData> pendingTransforms;
    std::uint64_t pendingSequence = 0;
    struct PrivateMesh
    {
        VansMeshBLAS blas;
        VansVKBuffer vertices, indices;
        bool needsStatic = false;
    };
    std::vector<VkDescriptorBufferInfo> vertexBindings, indexBindings;
    std::unordered_map<const VansMesh*, PrivateMesh> privateMeshes;
    std::shared_ptr<const std::vector<std::uint8_t>> acceptedCustom, pendingCustom;
    bool hasGlass = false;
    bool hasCloth = false, hasLeaves = false, hasSkin = false, hasHair = false;
    std::shared_ptr<const std::vector<std::uint8_t>> acceptedLeaves, pendingLeaves;
    std::shared_ptr<const std::vector<std::uint8_t>> acceptedSkin, pendingSkin;
    std::shared_ptr<const std::vector<std::uint8_t>> acceptedHair, pendingHair;
    std::uint64_t acceptedClothRevision{}, pendingClothRevision{};
    struct Decal
    {
        const VansRenderNode* node;
        const VansMaterial* material;
        std::uint32_t transformSlot, base;
        std::size_t frameIndex = SIZE_MAX;
        bool enabled = false;
        int priority = 0;
    };
    std::vector<Decal> decals;
    std::unordered_map<std::uint32_t, std::size_t> decalSlots;
    std::vector<PTDecalPage> decalPages;
    std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> decalBuffers;
    std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> decalUploaded{};
    bool UpdateDecals(const VansRenderSceneFrameSnapshot& frame, std::uint32_t slot, bool dirty)
    {
        if (decals.empty()) return false;
        for (auto& d : decals)
        {
            const auto* t = d.frameIndex < frame.transforms.size() ? &frame.transforms[d.frameIndex] : nullptr;
            const bool enabled = t && t->transformSlot == d.transformSlot && device->IsCurrentRenderProxyEnabled(t->proxy);
            const int priority = VansDecalSortPriority(*d.node, frame.materials);
            dirty |= enabled != d.enabled || d.priority != priority;
            d.enabled = enabled; d.priority = priority;
        }
        if (dirty)
        {
            std::vector<const Decal*> sorted;
            sorted.reserve(decals.size());
            for (const auto& d : decals)
                if (d.enabled && std::abs(glm::determinant(glm::mat3(frame.transforms[d.frameIndex].modelMatrix))) >= 1e-8f)
                    sorted.push_back(&d);
            std::stable_sort(sorted.begin(), sorted.end(), [](auto a, auto b) { return a->priority < b->priority; });
            decalPages.clear();
            for (std::size_t first = 0; first < sorted.size(); first += 32)
            {
                auto& page = decalPages.emplace_back();
                const auto count = std::min<std::size_t>(32, sorted.size() - first);
                glm::vec3 lo[32], hi[32], origin(std::numeric_limits<float>::max()), end(-origin);
                for (std::size_t i = 0; i < count; ++i)
                {
                    const auto& d = *sorted[first+i];
                    const auto& t = frame.transforms[d.frameIndex];
                    const auto& m = t.modelMatrix;
                    const glm::vec3 radius = glm::abs(glm::vec3(m[0])) + glm::abs(glm::vec3(m[1])) + glm::abs(glm::vec3(m[2]));
                    lo[i] = glm::vec3(m[3]) - radius; hi[i] = glm::vec3(m[3]) + radius;
                    origin = glm::min(origin, lo[i]); end = glm::max(end, hi[i]);
                    auto& layer = page.layers[i];
                    for (int axis = 0; axis < 3; ++axis) layer.rows[axis] = t.normalMatrix[axis]; // transpose(inverse(model))
                    const auto n = glm::normalize(glm::vec3(m[1]));
                    const auto x = glm::vec3(m[0]);
                    layer.normal = glm::vec4(n, t.scale.w);
                    layer.tangent = glm::vec4(glm::normalize(x - n * glm::dot(x,n)), t.position.w);
                    layer.binding = {d.material->GetGlobalMaterialIndex(), d.base, 0u, 0u};
                }
                const auto scale = float(PT_DECAL_BINS) / glm::max(end - origin, glm::vec3(1e-5f));
                page.origin = glm::vec4(origin, 0.f); page.scale = glm::vec4(scale, 0.f);
                for (auto& bits : page.mask) bits = glm::uvec4(0u);
                for (std::size_t i = 0; i < count; ++i)
                {
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        const auto bin = [&](float x) { return std::clamp(int((x-origin[axis])*scale[axis]), 0, PT_DECAL_BINS-1); };
                        for (int j = bin(lo[i][axis]); j <= bin(hi[i][axis]); ++j) page.mask[j][axis] |= 1u << i;
                    }
                }
            }
            decalUploaded.fill(false);
        }
        if (!decalUploaded[slot] && !decalPages.empty())
        {
            Require(decalBuffers[slot].SetBufferData(decalPages.data(), 0, decalPages.size() * sizeof(PTDecalPage)),
                "Decal projection upload failed");
            decalUploaded[slot] = true;
        }
        return dirty;
    }
    static VansTerrain* ActiveTerrain(const VansScene& scene)
    {
        auto* node = static_cast<VansTerrainRenderNode*>(scene.GetTerrainRenderNode());
        return node && node->IsEnabled() ? node->GetTerrain() : nullptr;
    }
    VansTerrain* terrain{};
    std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> neutralInteraction;
    glm::uvec4 terrainGrid{};
    VansMeshBLAS terrainBlas;
    VansVKBuffer terrainHeights, terrainBoxes;
    VkDescriptorSet terrainSet{};
    std::unique_ptr<VansComputeShader> terrainShader;
    struct TerrainDetail { glm::vec4 camera, response; float padding; } lastDetail{};
    static_assert(sizeof(TerrainDetail)==36);
    std::uint64_t interactionIdentity = 0;
    bool terrainBuilt = false;
    std::array<glm::vec4,5> terrainWeather{};
    void PrepareTerrain(std::vector<VansMaterialTextureBinding>& textures)
    {
        const auto& asset = *terrain->GetAssetSnapshot();
        const auto x = asset.width/8 + 1, y = asset.height/8 + 1;
        terrainGrid = {asset.width, asset.height, x, std::uint32_t(asset.layers.size())};
        const VkDeviceSize bytes = VkDeviceSize(asset.width)*asset.height*sizeof(float);
        const VkDeviceSize boxes = VkDeviceSize(x)*y*sizeof(VkAabbPositionsKHR);
        fixedBytes += bytes + boxes;
        Require(fixedBytes <= (std::uint64_t(config.memoryBudgetMiB) << 20) &&
            std::max(bytes,boxes) <= device->GetDeviceProperties().limits.maxStorageBufferRange,
            "Terrain heightfield exceeds path tracing budget or storage range");
        Allocate(terrainHeights, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        Allocate(terrainBoxes, boxes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
        VkAccelerationStructureInstanceKHR instance{};
        instance.transform = VansRayTracingTopLevel::Transform(glm::mat4(1.f));
        instance.mask = 0xff;
        instance.flags = VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
        for (std::size_t i=0; i<moving.size(); ++i)
        {
            if (!projection.transformRevision) moving[i].instanceData.Assign(scene->GetRayTracingGeometry().slots[0].instanceData.Rows());
            moving[i].instanceData.Append(instance);
        }
        projection.transformRevision = 1;
        instanceData.push_back({glm::mat4(1.f), {~0u,0u,std::uint32_t(textures.size()) << PT_TEXTURE_SHIFT,0u}});
        textures.emplace_back(terrain->GetSplatmap(0));
        textures.emplace_back(terrain->GetSplatmap(1));
        for (const auto& layer : asset.layers)
            for (const auto& guid : {layer.albedo,layer.normal,layer.roughness})
            {
                auto* texture = static_cast<VansTexture*>(scene->FindTextureAssetByGuid(guid.ToString()));
                Require(texture, "Path tracing terrain layer texture unavailable");
                textures.emplace_back(texture);
            }
    }
    enum class TerrainChange { None, CameraDetail, Content };
    TerrainChange RecordTerrain(VansVKCommandBuffer& command, std::uint32_t slot, const VansRenderSceneFrameSnapshot& source,
        const VansCameraDataGPU& camera)
    {
        if (!terrain) return TerrainChange::None;
        TerrainDetail detail{};
        const auto& input = source.terrainInteraction;
        if (input.enabled && !input.height.empty()) detail.padding = input.maxDisplacementMeters;
        // Beyond the displacement fade the entire heightfield is camera-independent.
        const float halfSize = terrain->GetTerrainSize() * .5f;
        const glm::vec3 lo(-halfSize, terrain->GetHeightOffset(), -halfSize);
        const glm::vec3 hi(halfSize, lo.y + terrain->GetMaxHeight(), halfSize);
        const glm::vec3 eye(camera.cameraPosition);
        if (terrain->IsTessellationEnabled() && terrain->IsHeightDetailEnabled() && terrain->GetHeightDetailStrength() > 0.f &&
            glm::distance(eye, glm::clamp(eye, lo, hi)) < terrain->GetTessellationDistance())
        {
            detail.camera = glm::vec4(glm::vec3(camera.cameraPosition), std::abs(camera.projectionMatrix[1][1])*extent.height);
            detail.response = {terrain->GetHeightDetailStrength(), terrain->GetHeightDetailFadeStart(),
                terrain->GetTessellationDistance(), terrain->GetTessellationTargetPixels()};
        }
        const bool parametersChanged = !terrainBuilt || detail.padding != lastDetail.padding ||
            detail.response != lastDetail.response;
        if (!parametersChanged && detail.camera == lastDetail.camera &&
            std::none_of(source.terrainUploads.begin(), source.terrainUploads.end(), [&](const auto& u) {
                return u.texture == VansRenderTerrainTexture::Height || detail.response.x > 0.f;
            }))
            return source.terrainUploads.empty() ? TerrainChange::None : TerrainChange::Content;
        terrainBuilt = false;
        lastDetail = detail;
        const auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, build = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        VkMemoryBarrier sync{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        sync.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        sync.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        command.PipelineBarrier(compute | build, compute | build, {sync});
        command.EnsureComputeShader(*terrainShader,{deformLayout,terrain->m_DescriptorSetLayout});
        const auto y = terrainGrid.y/8 + 1;
        command.DispatchCompute(*terrainShader,terrainGrid.z,y,1,{terrainSet,terrain->m_DescriptorSets.at(slot)},&detail,sizeof(detail));
        sync.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        sync.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        command.PipelineBarrier(compute,build | compute,{sync});
        VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
        auto& bounds = geometry.geometry.aabbs;
        bounds.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
        bounds.stride = sizeof(VkAabbPositionsKHR);
        bounds.data.deviceAddress = terrainBoxes.GetDeviceAddress(device->GetLogicDevice());
        const auto boxCount = VkDeviceSize(terrainGrid.z)*y;
        Require(boxCount && boxCount<=UINT32_MAX && boxCount<=terrainBoxes.GetBufferSize()/bounds.stride &&
            RayBuild::AddressRange(bounds.data.deviceAddress,boxCount*bounds.stride,8),
            "Invalid PT terrain acceleration structure box range");
        const bool first = !terrainBlas.handle;
        terrainBlas.Build(*device,command,geometry,static_cast<uint32_t>(boxCount),"Terrain",VansMeshBLAS::Mode::Static);
        if (first)
        {
            VkAccelerationStructureDeviceAddressInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
            info.accelerationStructure = terrainBlas.handle;
            const auto address = device->GetAccelerationAddress(&info);
            for (auto& top : moving) top.instanceData.SetReference(top.instanceData.Rows().size() - 1, address);
        }
        return parametersChanged || !source.terrainUploads.empty() ? TerrainChange::Content : TerrainChange::CameraDetail;
    }
    // 植被拓扑由 MatchesGeometry 校验。树木实例共享静态网格，草按原有实例顺序展开一次。
    VansPathGrassBuild grassBuild;
    struct GrassBatch
    {
        const VansVegetationSystem& system;
        const GrassRenderConfigGPU& part;
        VansVKBuffer& remap;
        VansPathGrassRange range;
        VansVKBuffer vertices, indices;
        VansMeshBLAS blas;
        VkDescriptorSet set{};
        std::uint32_t instance{}, meshIndex{};
        VansMeshBLAS::Triangles Input() const
        {
            return {VK_FORMAT_R32G32B32_SFLOAT, 24u, range.Vertices(), range.Indices(), VK_INDEX_TYPE_UINT32, part.mesh->m_AssetName};
        }
        GrassBatch(const VansVegetationSystem& s, const GrassRenderConfigGPU& p, VansVKBuffer& r, std::uint32_t count)
            : system(s), part(p), remap(r),
              range{p.mesh->GetMeshVertexCount(), p.mesh->GetIndexCount(), p.mesh->GetMeshVertexStride()/4,
                    count, s.GetSubBladeCount(), (p.mesh->GetDrawGeometry().indexType == VK_INDEX_TYPE_UINT16 ? 1u : 0u) |
                    (s.GetGrassView().blade == p.mesh ? 2u : 0u)} {}
    };
    std::deque<VansVKBuffer> grassRemaps;
    std::deque<GrassBatch> grassBatches;
    struct DeformedMesh
    {
        const VansMesh* mesh;
        VansVertexDeformationState binding;
        std::uint32_t poseIndex = ~0u;
        const VansRenderNode* cloth{};
        const VansVKBuffer* source{};
        std::uint64_t revision{};
        std::uint32_t meshIndex, instance = ~0u;
        std::uint32_t vertexBank = 0, previousBinding = ~0u;
        VansPathSkinRange skinRange{};
        VkDeviceSize VertexBytes() const { return mesh->GetGpuBuffers().vertices.GetBufferSize(); }
        struct Frame
        {
            VansVKBuffer vertices;
            VansMeshBLAS blas;
            VkDescriptorSet set{};
            std::uint64_t submitted{};
        };
        std::array<Frame, VansCommandRecordingConfig::MaximumFramesInFlight> frames;
    };
    std::deque<DeformedMesh> deformed;
    // A one-slot renderer still needs both vertex poses, but only one BLAS.
    std::size_t VertexBanks() const { return localSampling && UsesMotion(config.realtime) ? 2u : sets.size(); }
    // Include lazy builds before publishing the mode, including the second slot
    // and a later transition from a borrowed static TLAS to a moving scene.
    VkDeviceSize CheckBudget(VkDeviceSize& volumeBytes)
    {
        const auto measure = [&](const VkAccelerationStructureGeometryKHR& geo, std::uint32_t count, bool dynamic) {
            const auto bytes = RayBuild::Measure(*device, RayBuild::Describe(geo,dynamic), count);
            return bytes.storage + bytes.scratch;
        };
        VkAccelerationStructureGeometryKHR geo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        const auto count = std::uint32_t(instanceData.size());
        fixedBytes += sets.size() * (count * sizeof(VkAccelerationStructureInstanceKHR) + measure(geo,count,true));
        if (terrain)
        {
            geo.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
            geo.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
            geo.geometry.aabbs.stride = sizeof(VkAabbPositionsKHR);
            fixedBytes += measure(geo,terrainGrid.z*(terrainGrid.y/8+1),false);
        }
        for (const auto& grass : grassBatches)
            fixedBytes += VkDeviceSize(grass.range.Vertices()) * 24 +
                measure(RayBuild::Triangles(grass.Input()), grass.range.Indices() / 3, false);
        for (const auto& stream : deformed)
        {
            const auto input = RayBuild::Mesh(*stream.mesh);
            fixedBytes += VertexBanks() * stream.VertexBytes() +
                sets.size() * measure(RayBuild::Triangles(input),input.indexCount/3,true);
        }
        constexpr auto lights = VANS_MAX_DIRECTION_LIGHTS + VANS_MAX_POINT_LIGHTS + VANS_MAX_SPOT_LIGHTS + VANS_MAX_RECT_LIGHTS;
        const auto lightBanks = config.mode==VansRenderMode::PathTracing && config.realtime.maxHistoryFrames ? 2u : 1u;
        const auto total = fixedBytes + sets.size() * ((lights + emitterCount + PT_SKY_CELLS) * sizeof(float) +
            lightBanks * lights * sizeof(PTLightGPU));
        const auto beforeOptional = fixedBytes;
        if (config.RequestsSHaRC())
        {
            const auto entries = 1u << config.realtime.sharcLog2Entries;
            const auto bytes = 40ull*entries + 16 + sets.size()*sizeof(SharcFrame);
            if (!device->SupportsSHaRC()) sharcFailure = "SHaRC device capabilities unavailable";
            else if (16ull*entries > device->GetDeviceProperties().limits.maxStorageBufferRange)
                sharcFailure = "SHaRC exceeds storage buffer range";
            else if (total+bytes > (std::uint64_t(config.memoryBudgetMiB)<<20))
                sharcFailure = "SHaRC exceeds PT budget. Reduce cache capacity";
            else
            {
                sharc = std::make_unique<Sharc>();
                sharc->entries = entries;
                fixedBytes += bytes;
            }
            if (sharcFailure) { VANS_LOG_WARN("[SHaRC] " << sharcFailure); }
        }
        // Optional geometry after the ReGIR table, rebuilt with its frame slot.
        // Reserve at most 4 MiB per slot. Larger tables resolve the rest from meshes.
        if (localSampling && !sharc && emitterCount)
        {
            const auto bytes = std::min<VkDeviceSize>(VkDeviceSize(emitterCount)*4*sizeof(glm::vec4), 4u<<20);
            if (total + sets.size()*bytes <= (std::uint64_t(config.memoryBudgetMiB)<<20) &&
                volumeBytes + bytes <= device->GetDeviceProperties().limits.maxStorageBufferRange)
            {
                volumeBytes += bytes;
                fixedBytes += sets.size()*bytes;
            }
        }
        const auto required = (total + (1u<<20) - 1) >> 20;
        if (required > config.memoryBudgetMiB)
            throw std::runtime_error("Path tracing requires " + std::to_string(required) + " MiB including acceleration structures (budget " +
                std::to_string(config.memoryBudgetMiB) + " MiB)");
        return (std::uint64_t(config.memoryBudgetMiB)<<20) - total - (fixedBytes-beforeOptional);
    }
    VkDescriptorSetLayout deformLayout{}, grassLayout{};
    std::unique_ptr<VansComputeShader> skinShader, grassShader;
    VansRenderPublishedArray<VansRenderAnimationFrameData, 1> acceptedPoses, pendingPoses;
    std::vector<std::uint8_t> dirtyPoses;
    VansMeshGpuBuffers SourceBuffers(const VansMesh& mesh) const
    {
        if (mesh.m_SupportRayTracing) return mesh.GetGpuBuffers();
        const auto& local = privateMeshes.at(&mesh);
        return {local.vertices, local.indices};
    }
    void PrepareDeformation(bool hasSkeletons)
    {
        auto& native = device->GetLogicDevice();
        const auto createLayout = [&](VkDescriptorSetLayout& layout, bool grass) {
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            for (std::uint32_t i = 0; i < (grass ? 7u : 6u); ++i)
            {
                const auto type = grass && i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                bindings.push_back({i, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
            }
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount = static_cast<std::uint32_t>(bindings.size()); info.pBindings = bindings.data();
            Require(vkCreateDescriptorSetLayout(native, &info, nullptr, &layout) == VK_SUCCESS, "PT deformation layout failed");
        };
        const auto load = [&](VansPathTracingProgram program, VkDescriptorSetLayout layout) {
            auto shader = VansShaderManager::Get().LoadBuiltInComputeInstance(MakePathTracingShaderEntry(program), native);
            Require(bool(shader), "PT deformation program unavailable");
            shader->GetComputePipeline(native, {layout});
            return shader;
        };
        if (hasSkeletons || terrain) createLayout(deformLayout, false);
        if (terrain)
        {
            terrainShader = VansShaderManager::Get().LoadBuiltInComputeInstance(
                MakePathTracingShaderEntry(VansPathTracingProgram::Terrain), native);
            Require(bool(terrainShader), "PT terrain shader unavailable");
            terrainShader->GetComputePipeline(native, {deformLayout, terrain->m_DescriptorSetLayout});
            VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocate.descriptorPool = pool; allocate.descriptorSetCount = 1; allocate.pSetLayouts = &deformLayout;
            Require(vkAllocateDescriptorSets(native, &allocate, &terrainSet) == VK_SUCCESS, "PT terrain descriptor allocation failed");
            const VkDescriptorBufferInfo data[] = {BufferInfo(terrainBoxes), BufferInfo(terrainHeights)};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = terrainSet; write.descriptorCount = 2; write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = data;
            vkUpdateDescriptorSets(native, 1, &write, 0, nullptr);
        }
        if (hasSkeletons) skinShader = load(VansPathTracingProgram::Skin, deformLayout);
        if (!grassBatches.empty())
        {
            createLayout(grassLayout, true);
            grassShader = load(VansPathTracingProgram::Grass, grassLayout);
            for (auto& grass : grassBatches)
            {
                Allocate(grass.vertices, VkDeviceSize(grass.range.Vertices()) * 24, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
                vertexBindings[grass.meshIndex] = BufferInfo(grass.vertices);
                VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                allocate.descriptorPool = pool; allocate.descriptorSetCount = 1; allocate.pSetLayouts = &grassLayout;
                Require(vkAllocateDescriptorSets(native, &allocate, &grass.set) == VK_SUCCESS, "PT grass descriptor allocation failed");
                const auto input = SourceBuffers(*grass.part.mesh);
                const auto view = grass.system.GetGrassView();
                const VkDescriptorBufferInfo data[] = {BufferInfo(grass.remap), BufferInfo(view.scatter),
                    BufferInfo(view.instances), BufferInfo(input.vertices), BufferInfo(input.indices),
                    BufferInfo(grass.vertices), BufferInfo(grass.indices)};
                VkWriteDescriptorSet writes[7]{};
                for (std::uint32_t i = 0; i < 7; ++i)
                {
                    auto& write = writes[i];
                    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    write.dstSet = grass.set; write.dstBinding = i; write.descriptorCount = 1;
                    write.descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    write.pBufferInfo = data + i;
                }
                vkUpdateDescriptorSets(native, 7, writes, 0, nullptr);
            }
        }
        for (auto& stream : deformed)
        {
            const auto input = SourceBuffers(*stream.mesh);
            const auto& binding = stream.binding;
            const auto vertexBytes = stream.VertexBytes();
            if (!stream.cloth)
            {
                static_assert(sizeof(VertexBoneID) == 16 && sizeof(VertexBoneWeight) == 16);
                const auto& limits = device->GetDeviceProperties().limits;
                stream.skinRange = {stream.mesh->GetMeshVertexCount(), stream.mesh->GetMeshVertexStride() / 2};
                Require(stream.skinRange.Fits(binding.gpuBinding->GetSkinVertexCount(binding.submeshIndex),
                    input.vertices.GetBufferSize(), binding.boneIDBuffer->GetBufferSize(),
                    binding.boneWeightBuffer->GetBufferSize(), vertexBytes, limits.maxStorageBufferRange,
                    limits.maxComputeWorkGroupCount[0]), "PT skin inputs or dispatch range do not cover the mesh");
            }
            for (std::uint32_t bank = 0; bank < VertexBanks(); ++bank)
            {
                const std::uint32_t slot = sets.size()==1 ? 0u : bank;
                auto& frame = stream.frames[bank];
                Allocate(frame.vertices, vertexBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    (stream.cloth ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0u) |
                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
                if (!bank && stream.previousBinding != ~0u)
                    vertexBindings[stream.previousBinding] = BufferInfo(frame.vertices);
                if (stream.cloth) continue;
                const auto& pose = binding.gpuBinding->GetCurrentPoseBuffer(slot);
                Require(pose.GetBufferSize() == sizeof(BoneMatricesSSBO), "PT skin pose buffer has the wrong size");
                VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                allocate.descriptorPool = pool; allocate.descriptorSetCount = 1; allocate.pSetLayouts = &deformLayout;
                Require(vkAllocateDescriptorSets(native, &allocate, &frame.set) == VK_SUCCESS, "PT deformation descriptor allocation failed");
                VkDescriptorBufferInfo buffers[] = {BufferInfo(input.vertices), BufferInfo(*binding.boneIDBuffer),
                    BufferInfo(*binding.boneWeightBuffer), BufferInfo(pose), BufferInfo(frame.vertices)};
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                write.dstSet = frame.set;
                write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                write.descriptorCount = 5; write.pBufferInfo = buffers;
                vkUpdateDescriptorSets(native, 1, &write, 0, nullptr);
            }
        }
    }
    void RecordStaticGrass(VansVKCommandBuffer& command, std::uint32_t slot)
    {
        if (grassBatches.empty()) return;
        // 当前槽已通过 WaitForFrameContextRingSlot。其他在途槽仅读几何与 BLAS，不引用建造临时区。
        if (grassBuild.RetireScratch(slot))
            for (auto& grass : grassBatches) grass.blas.scratch.DestroyVulkanBuffer(device->GetLogicDevice());
        if (grassBuild.Ready()) return;
        // 常驻页可能在本帧才完成复制，不能把草展开提前到配置阶段。
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready});
        command.EnsureComputeShader(*grassShader, {grassLayout});
        for (const auto& grass : grassBatches)
        {
            const auto groups = grass.range.Groups();
            const auto x = std::min(groups, 65535u);
            command.DispatchCompute(*grassShader, x, (groups + x - 1u) / x, 1, {grass.set}, &grass.range, sizeof(grass.range));
        }
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, {ready});
        for (auto& grass : grassBatches)
        {
            grass.blas.Build(*device, command, grass.Input(), {grass.vertices, grass.indices}, VansMeshBLAS::Mode::Static);
            VkAccelerationStructureDeviceAddressInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
            info.accelerationStructure = grass.blas.handle;
            const auto address = device->GetAccelerationAddress(&info);
            Require(address != 0, "PT grass BLAS has no device address");
            for (auto& top : moving) top.instanceData.SetReference(grass.instance, address);
        }
    }
    bool RecordDeformation(VansVKCommandBuffer& command, std::uint32_t slot, const VansRenderSceneFrameSnapshot& source)
    {
        if (deformed.empty()) return false;
        pendingPoses = source.animations;
        // A published page holds one pose. Avoid reskinning every character when only one moves.
        const bool remapped = pendingPoses.size() != acceptedPoses.size();
        std::fill(dirtyPoses.begin(),dirtyPoses.end(),remapped);
        if (!remapped && !dirtyPoses.empty()) pendingPoses.ForEachChangedPage(acceptedPoses, [&](auto index, auto pose, auto) {
            dirtyPoses.at(pose->animationNodeIndex) = 1;
            dirtyPoses.at(acceptedPoses[index].animationNodeIndex) = 1;
        });
        bool changed = false, copy = false, dispatch = false;
        for (auto& stream : deformed)
        {
            bool dirty = stream.poseIndex != ~0u && dirtyPoses.at(stream.poseIndex);
            const auto oldBank = stream.vertexBank;
            const auto& frame = stream.frames[slot];
            if (stream.cloth)
            {
                const auto* binding = stream.cloth->m_ClothRenderBinding;
                stream.source = binding ? binding->PreparedVertices(slot, dirty) : nullptr;
                Require(stream.source && stream.source->GetBufferSize() == frame.vertices.GetBufferSize(),
                    "Cloth vertex stream does not match the current path tracing slot");
            }
            if (!stream.revision || dirty) { ++stream.revision; changed = true; }
            stream.vertexBank = stream.previousBinding != ~0u && sets.size()==1 ? oldBank ^ unsigned(dirty) : slot;
            if (stream.previousBinding != ~0u && dirty)
            {
                auto& data = instanceData[stream.instance];
                const bool paired = historyValid && oldBank != stream.vertexBank;
                data.toPrevious = paired ? data.objectToWorld : glm::mat4(0.f);
                if (paired)
                {
                    data.toPrevious[3][3] = -1.f;
                    vertexBindings[stream.previousBinding] = BufferInfo(stream.frames[oldBank].vertices);
                }
                movingSurfaces.push_back(stream.instance);
            }
            vertexBindings[stream.meshIndex] = BufferInfo(stream.frames[stream.vertexBank].vertices);
            if (stream.revision == frame.submitted) continue;
            if (stream.cloth) copy = true;
            else dispatch = true;
        }
        if (!copy && !dispatch) return changed;
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        if (copy)
        {
            ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, {ready});
        }
        if (localSampling && dispatch)
        {
            ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready});
        }
        if (dispatch) command.EnsureComputeShader(*skinShader, {deformLayout});
        for (auto& stream : deformed)
        {
            if (stream.revision == stream.frames[slot].submitted) continue;
            const auto& frame = stream.frames[stream.vertexBank];
            if (stream.cloth)
                command.CopyBuffer(stream.source->GetNativeBuffer(), frame.vertices.GetNativeBuffer(), 0, 0, frame.vertices.GetBufferSize());
            else
            {
                const auto& range = stream.skinRange;
                command.DispatchCompute(*skinShader, range.Groups(), 1, 1, {frame.set}, &range, sizeof(range));
            }
        }
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | (copy ? VK_ACCESS_TRANSFER_WRITE_BIT : 0u);
        ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (copy ? VK_PIPELINE_STAGE_TRANSFER_BIT : 0u),
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready});
        for (auto& stream : deformed)
        {
            auto& frame = stream.frames[slot];
            if (stream.revision == frame.submitted) continue;
            const auto mode = frame.submitted ? VansMeshBLAS::Mode::Refit : VansMeshBLAS::Mode::Dynamic;
            frame.blas.Build(*device, command, *stream.mesh,
                {stream.frames[stream.vertexBank].vertices, SourceBuffers(*stream.mesh).indices}, mode);
            if (!frame.submitted)
            {
                VkAccelerationStructureDeviceAddressInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
                info.accelerationStructure = frame.blas.handle;
                const auto address = device->GetAccelerationAddress(&info);
                Require(address != 0, "PT dynamic BLAS has no device address");
                moving[slot].instanceData.SetReference(stream.instance, address);
            }
        }
        return changed;
    }
    struct Surface
    {
        const VansMesh* mesh;
        const VansMaterial* material;
        VansRenderNode* node;
        const glm::mat4* placement{};
        std::uint32_t flags{};
        GrassBatch* grass{};
    };
    void PrepareGeometry(std::vector<VansRayTracingMeshLayout>& layouts, std::vector<Surface>& surfaces)
    {
        const auto& shared = scene->GetRayTracingGeometry();
        vertexBindings = shared.vertexBindings;
        indexBindings = shared.indexBindings;
        layouts = shared.meshLayouts;
        std::unordered_map<const VansMesh*, std::uint32_t> meshes;
        const auto sharedCount = shared.instanceNodes.size();
        surfaces.reserve(sharedCount + scene->GetOpaqueRenderNodes().size() + scene->GetTransparentRenderNodes().size() + scene->GetHairRenderNodes().size());
        for (auto* node : shared.instanceNodes)
        {
            meshes.emplace(node->m_Mesh, shared.instanceGeometry.at(surfaces.size()));
            surfaces.push_back({node->m_Mesh, node->m_Material, nullptr});
        }
        for (const auto* group : {&scene->GetOpaqueRenderNodes(), &scene->GetTransparentRenderNodes(), &scene->GetHairRenderNodes()})
            for (auto* node : *group)
                if (node && node->IsEnabled() && node->m_Mesh && shared.MeshIndex(node) < 0)
                    surfaces.push_back({node->m_Mesh, node->m_Material, node});
        // Trace the full resident population, never the camera's compacted draw list.
        if (vegetation)
            vegetation->ForEach([&](const VansVegetationSystem& system) {
                if (!system.HasTrees()) return;
                for (const auto& part : system.GetTreeDrawConfigsGPU())
                {
                    if (part.visibilityGroupIndex || part.purpose == TreeDrawPurpose::ShadowOnly ||
                        part.partType == TreePartType::Billboard) continue;
                    const bool leaf = part.partType == TreePartType::Leaves;
                    Require(part.mesh && part.material && part.material->m_MaterialType == VAN_PBR,
                        "Path tracing requires an authored PBR tree part");
                    hasLeaves |= leaf;
                    for (const auto& tree : system.GetTreeInstances())
                        surfaces.push_back({part.mesh, part.material, nullptr, &tree.modelMatrix, PT_TREE | (leaf ? PT_LEAF : 0u)});
                }
            });
        if (vegetation) vegetation->VisitGrassPools([&](const VansVegetationSystem& system,
            const std::vector<GrassInstanceRange>& pages) {
            std::vector<std::uint32_t> ids;
            for (const auto& page : pages)
                for (std::uint32_t i = 0; i < page.instanceCount; ++i) ids.push_back(page.baseInstance + i);
            if (ids.empty()) return;
            auto& remap = grassRemaps.emplace_back();
            Allocate(remap, ids.size() * sizeof(ids[0]), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, ids.data());
            fixedBytes += remap.GetBufferSize();
            const auto blades = ids.size() * system.GetSubBladeCount();
            for (const auto& part : system.GetRenderConfigsGPU())
            {
                if (part.lod) continue;
                Require(part.mesh && part.material && part.material->m_MaterialType == VAN_GRASS,
                    "Path tracing requires an authored grass part");
                const auto limit = device->GetDeviceProperties().limits.maxStorageBufferRange;
                Require(blades && system.GetSubBladeCount() <= 32 && part.mesh->GetMeshVertexCount() && part.mesh->GetIndexCount() &&
                    blades * part.mesh->GetMeshVertexCount() * 24 <= limit &&
                    blades * part.mesh->GetIndexCount() * 4 <= limit, "Grass geometry exceeds a device buffer range");
                auto& grass = grassBatches.emplace_back(system, part, remap, static_cast<std::uint32_t>(blades));
                const auto bytes = VkDeviceSize(grass.range.Indices()) * 4;
                Require(fixedBytes + bytes + VkDeviceSize(grass.range.Vertices()) * 24 <=
                    (std::uint64_t(config.memoryBudgetMiB) << 20), "Grass exceeds the PT memory budget");
                Allocate(grass.indices, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
                fixedBytes += bytes;
                static const glm::mat4 identity(1.f);
                surfaces.push_back({part.mesh, part.material, nullptr, &identity, PT_GRASS, &grass});
            }
        });
        instanceData.resize(surfaces.size());
        for (std::size_t i = 0; i < sharedCount; ++i) instanceData[i].geometry.x = shared.instanceGeometry[i];
        if (surfaces.size() == sharedCount) return;
        for (std::size_t i = sharedCount; i < surfaces.size(); ++i)
        {
            const auto* node = surfaces[i].node;
            const auto* mesh = surfaces[i].mesh;
            const bool skinned = node && node->HasValidSkeletalSkinningResources();
            const auto* cloth = node ? node->m_ClothRenderBinding : nullptr;
            Require(!node || cloth || !node->m_HasSkeletonBone || skinned, "Path tracing needs a valid deformation stream");
            const auto meshIndex = static_cast<std::uint32_t>(layouts.size());
            auto* grass = surfaces[i].grass;
            if (!cloth && !skinned && !grass && !meshes.emplace(mesh, meshIndex).second) continue;
            auto layout = DescribeRayTracingMesh(*mesh);
            if (grass)
            {
                const bool blade = grass->system.GetGrassView().blade == mesh;
                Require(blade ? layout.offsets == glm::uvec4(32, 0, 12, 20) && layout.formats.x == 7u :
                    (layout.offsets.x == 16u || layout.offsets.x == 24u) && layout.offsets.y == 0u &&
                    layout.offsets.z == 6u && layout.offsets.w == 10u && !layout.formats.x, "Unsupported grass vertex format");
                layout.offsets = {24u, 0u, 12u, 16u}; layout.formats = {1u, 0u, 0u, 0u};
                grass->instance = static_cast<std::uint32_t>(i);
                grass->meshIndex = meshIndex;
            }
            Require(mesh->HasGpuGeometry() && layout.offsets.y == 0 && (grass || !(layout.formats.x & 1u)),
                "Path tracing requires a packed position stream for BLAS");
            if (cloth || skinned)
            {
                Require((layout.offsets.x == 16u || layout.offsets.x == 24u) && layout.offsets.z == 6u &&
                    layout.offsets.w == 10u && !layout.formats.x, "Unsupported deformable stream layout");
                auto& stream = deformed.emplace_back();
                stream.mesh = mesh; stream.cloth = cloth ? node : nullptr; stream.binding = node->m_VertexDeformationState;
                if (!cloth)
                {
                    const auto& nodes = scene->GetAnimationNodes();
                    if (dirtyPoses.empty()) dirtyPoses.resize(nodes.size());
                    const auto pose = std::find(nodes.begin(),nodes.end(),stream.binding.poseSource);
                    Require(pose != nodes.end(),"PT skin pose is not registered with the scene");
                    stream.poseIndex = static_cast<std::uint32_t>(pose-nodes.begin());
                }
                stream.meshIndex = meshIndex; stream.instance = static_cast<std::uint32_t>(i);
            }
            else if (!grass && !mesh->GetBLAS()) privateMeshes[mesh].needsStatic = true;
            layouts.push_back(layout);
            const auto buffers = mesh->GetGpuBuffers();
            if (mesh->m_SupportRayTracing)
            {
                vertexBindings.push_back(BufferInfo(buffers.vertices));
                indexBindings.push_back(BufferInfo(grass ? grass->indices : buffers.indices));
                continue;
            }
            // Raster-only uploads lack storage/device-address usage. Copy once, on PT activation only.
            auto& local = privateMeshes[mesh];
            const auto usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
            if (!cloth && !local.vertices.GetNativeBuffer())
            {
                Allocate(local.vertices, buffers.vertices.GetBufferSize(), usage);
                fixedBytes += local.vertices.GetBufferSize();
            }
            if (!local.indices.GetNativeBuffer())
            {
                Allocate(local.indices, buffers.indices.GetBufferSize(), usage);
                fixedBytes += local.indices.GetBufferSize();
            }
            vertexBindings.push_back(BufferInfo(local.vertices));
            indexBindings.push_back(BufferInfo(grass ? grass->indices : local.indices));
        }
        if (!privateMeshes.empty())
        {
            auto& cmd = device->GetMaintenanceGraphicsCommandBuffer();
            auto& native = device->GetLogicDevice();
            Require(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "PT geometry upload could not begin");
            try
            {
                for (auto& [mesh, local] : privateMeshes)
                {
                    const auto buffers = mesh->GetGpuBuffers();
                    if (mesh->m_SupportRayTracing) continue;
                    if (local.vertices.GetNativeBuffer())
                        cmd.CopyBuffer(buffers.vertices.GetNativeBuffer(), local.vertices.GetNativeBuffer(), 0, 0, buffers.vertices.GetBufferSize());
                    cmd.CopyBuffer(buffers.indices.GetNativeBuffer(), local.indices.GetNativeBuffer(), 0, 0, buffers.indices.GetBufferSize());
                }
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
                cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready}, {}, {});
                std::uint64_t scratch = 0;
                for (auto& [mesh, local] : privateMeshes)
                {
                    if (!local.needsStatic) continue;
                    local.blas.Build(*device, cmd, *mesh, SourceBuffers(*mesh));
                    fixedBytes += local.blas.storage.GetBufferSize();
                    scratch += local.blas.scratch.GetBufferSize();
                    Require(fixedBytes + scratch <= (std::uint64_t(config.memoryBudgetMiB) << 20), "PT geometry exceeds memory budget");
                }
                ready.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
                cmd.PipelineBarrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready}, {}, {});
                Require(cmd.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device->GetGraphicsQueue(), native,
                    {cmd.GetVKCommandBuffer()}, {}, {}, cmd.m_CommandBufferFinishSubmitFence, true), "PT geometry upload failed");
            }
            catch (...) { cmd.ResetCommandBuffer(false); throw; }
            Require(cmd.ResetCommandBuffer(false), "PT geometry upload reset failed");
            for (auto& item : privateMeshes) item.second.blas.scratch.DestroyVulkanBuffer(native);
        }
        auto instances = shared.slots[0].instanceData.Rows();
        auto stream = deformed.begin();
        instances.reserve(surfaces.size());
        for (std::size_t i = sharedCount; i < surfaces.size(); ++i)
        {
            const auto& surface = surfaces[i];
            const auto* mesh = surface.mesh;
            VkAccelerationStructureInstanceKHR instance{};
            auto& index = instanceData[i].geometry.x;
            if (surface.grass)
                index = surface.grass->meshIndex;
            else if (stream != deformed.end() && stream->instance == i)
                index = (stream++)->meshIndex;
            else
            {
                index = meshes.at(mesh);
                VkAccelerationStructureDeviceAddressInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
                info.accelerationStructure = mesh->GetBLAS() ? mesh->GetBLAS() : privateMeshes.at(mesh).blas.handle;
                instance.accelerationStructureReference = device->GetAccelerationAddress(&info);
            }
            instance.transform = VansRayTracingTopLevel::Transform(surface.placement ?
                *surface.placement : surface.node->GetTransformMatrix());
            instance.mask = 0xff;
            const auto* material = surface.material;
            const bool cutout = (surface.flags & PT_TREE) ? (surface.flags & PT_LEAF) != 0u :
                material && material->m_MaterialType == VAN_PBR && static_cast<const VansPBRMaterial*>(material)->m_AlphaTestEnabled;
            if (cutout || surface.grass || (material && (material->m_MaterialType == VAN_PBR_TRANSMISSION ||
                material->m_MaterialType == VAN_TRANSPARENT || material->m_MaterialType == VAN_CLOTH || material->m_MaterialType == VAN_HAIR)))
                instance.flags = VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
            instances.push_back(instance);
        }
        for (std::size_t i = 1; i < moving.size(); ++i) moving[i].instanceData.Assign(instances);
        moving.front().instanceData.Assign(std::move(instances));
        projection.transformRevision = 1;
    }
    ~State()
    {
        if (!device) return;
        auto& native = device->GetLogicDevice();
        if (sharc)
        {
            for (auto& b : sharc->buffers) b.DestroyVulkanBuffer(native);
            sharc.reset();
        }
        if (sharedPrimary) { sharedPrimary->queue.DestroyVulkanBuffer(native); sharedPrimary.reset(); }
        if (primary) { primary->Destroy(native); primary.reset(); }
        shader.reset(); lightPower.reset(); skinShader.reset(); grassShader.reset();
        if (localSampling)
        {
            for (auto& frame : localSampling->frames)
                for (auto* buffer : {&frame.parameters,&frame.volumes,&frame.proposals,&frame.reuse,&frame.neural}) buffer->DestroyVulkanBuffer(native);
            localSampling->lobeShare.DestroyVulkanBuffer(native);
            localSampling->cameraVolume.DestroyVulkanBuffer(native);
            for (auto& buffer : localSampling->history) buffer.DestroyVulkanBuffer(native);
            for (auto& buffer : localSampling->replay) buffer.DestroyVulkanBuffer(native);
            localSampling.reset();
        }
        terrainShader.reset();
        terrainBlas.Destroy(*device);
        terrainBoxes.DestroyVulkanBuffer(native); terrainHeights.DestroyVulkanBuffer(native);
        if (grassLayout) vkDestroyDescriptorSetLayout(native, grassLayout, nullptr);
        for (auto& grass : grassBatches)
        {
            grass.blas.Destroy(*device);
            grass.vertices.DestroyVulkanBuffer(native);
            grass.indices.DestroyVulkanBuffer(native);
        }
        for (auto& remap : grassRemaps) remap.DestroyVulkanBuffer(native);
        if (deformLayout) vkDestroyDescriptorSetLayout(native, deformLayout, nullptr);
        for (auto& stream : deformed)
            for (auto& frame : stream.frames)
            {
                frame.blas.Destroy(*device);
                frame.vertices.DestroyVulkanBuffer(native);
            }
        for (auto& item : privateMeshes)
        {
            item.second.blas.Destroy(*device);
            item.second.vertices.DestroyVulkanBuffer(native);
            item.second.indices.DestroyVulkanBuffer(native);
        }
        if (pool) vkDestroyDescriptorPool(native, pool, nullptr);
        if (layout) vkDestroyDescriptorSetLayout(native, layout, nullptr);
        for (auto* buffer : {&meshLayouts, &emitters, &accumulation}) buffer->DestroyVulkanBuffer(native);
        for (auto& buffer : instances) buffer.DestroyVulkanBuffer(native);
        for (auto& buffer : decalBuffers) buffer.DestroyVulkanBuffer(native);
        for (auto& buffer : neutralInteraction) buffer.DestroyVulkanBuffer(native);
        for (auto& buffer : parameters) buffer.DestroyVulkanBuffer(native);
        for (auto& buffer : lights) buffer.DestroyVulkanBuffer(native);
        for (auto& buffer : lightCdf) buffer.DestroyVulkanBuffer(native);
    }
    void Allocate(VansVKBuffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage, const void* data = nullptr)
    {
        auto& native = device->GetLogicDevice();
        Require(buffer.CreatVulkanBuffer(native, std::max<VkDeviceSize>(bytes, 16), VK_FORMAT_UNDEFINED, usage,
            data || (usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT :
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Path tracing buffer allocation failed");
        if (data && bytes) Require(buffer.SetBufferData(data, 0, bytes), "Path tracing buffer upload failed");
    }
};

VansPathTracer::VansPathTracer() : m_State(std::make_unique<State>()) {}
VansPathTracer::~VansPathTracer() = default;
VansPathGBuffer* VansPathTracer::GBuffer() const
{
    auto* work = m_State ? m_State->sharedPrimary.get() : nullptr;
    return work && work->mode==VansPathGBuffer::Reuse ? work : nullptr;
}
const char* VansPathTracer::SHaRCFailure() const { return m_State->sharcFailure; }
const char* VansPathTracer::NRCFailure() const { return m_State->nrcFailure; }
bool VansPathTracer::MatchesGeometry(const VansScene& scene) const
{
    const auto& state = *m_State;
    const auto& decals = scene.GetDecalRenderNodes();
    if (decals.size() != state.decals.size()) return false;
    for (std::size_t i = 0; i < decals.size(); ++i)
        if (decals[i] != state.decals[i].node || decals[i]->m_Material != state.decals[i].material ||
            std::uint32_t(decals[i]->m_TransfromIndex) != state.decals[i].transformSlot) return false;
    return state.scene == &scene && state.sets.size() == state.device->GetConfiguredFramesInFlight() &&
        state.terrain == State::ActiveTerrain(scene) &&
        state.geometryRevision == scene.GetRayTracingGeometryRevision() &&
        state.vegetation == scene.GetVegetationCollection() &&
        (!state.vegetation || state.vegetationRevision == state.vegetation->Revision());
}
bool VansPathTracer::ConfigureAtIdle(std::unique_ptr<VansPathTracer>& active, VansVKDevice& device,
    VansScene& scene, const VansPathTracingConfig& config, std::string& error, bool debugPreviews,
    const VansRenderSceneFrameSnapshot* prepared)
{
    // Only ordinary real-time paths have a single, explicit scattering chain.
#ifdef FOREST_SHIPPING
    debugPreviews = false;
#endif
    const bool lightingViews = debugPreviews && config.mode == VansRenderMode::PathTracing &&
        config.realtime.indirect == VansPathIndirect::PathTrace;
    std::unique_ptr<VansPathTracer> candidate;
    auto* vegetation = scene.GetVegetationCollection();
    bool expanded = false;
    const auto updateGrass = [&](bool wholeWorld, std::string& reason) {
        const auto& camera = device.GetCameraData();
        return vegetation->UpdateResidency(scene, device, camera.cameraPosition, camera.viewProjectionMatrix,
            device.GetFrameResourceSlot(), reason, wholeWorld);
    };
    try
    {
        const auto capabilities = device.GetPathTracingCapabilities();
        Require(capabilities.hardwareSupported, capabilities.reason.c_str());
        Require(config.mode != VansRenderMode::Raster && ValidatePathTracingConfig(config,error), "Invalid path tracing configuration");
        Require(scene.IsSceneReady(), "Path tracing requires a ready scene");
        Require(scene.GetForwardOpaquePreAtmosphereRenderNodes().empty(),
            "Path tracing cannot yet represent forward-only opaque surfaces");
        Require(scene.GetSkyLighting().Radiance(), "Path tracing requires the scene radiance cubemap");
        // 延迟创建时主线程可能已在准备下一帧。只校验当前帧的不可变快照，
        // 显式切换配置时才在空闲点同步取得场景介质。
        if (prepared) CheckFog(prepared->worldFog);
        else if (auto* media = scene.GetNearMediaSystem()) CheckFog(media->CaptureWorldFog());
        // Select the same primary resources for reuse and creation. Only the optional single-sample paths differ.
        using G = VansPathGBuffer;
        const auto* request = lightingViews && config.samplesPerPixel==1 && config.realtime.denoiser!=VansPathDenoiser::Off
            ? RenderDiagnosticOption("FORESTENGINE_PT_RASTER_PRIMARY") : nullptr;
        const std::string_view primary = request ? request : "";
        const auto pixels = std::uint64_t(device.GetRenderWidth())*device.GetRenderHeight();
        const auto& limits = device.GetDeviceProperties().limits;
        const bool visibility = primary=="1" && device.GetDeviceFeatures().fragmentStoresAndAtomics &&
            pixels*8 <= limits.maxStorageBufferRange;
        const auto needsVisibility = [visibility](const State& s) {
            // PrepareTerrain appends one non-mesh instance after the triangle surfaces.
            return visibility && s.instanceData.size() > (s.terrain ? 1u : 0u);
        };
        const auto queueBytes = primary=="rays" ? G::QueueBytes(pixels) : 0;
        const unsigned mode = primary=="gbuffer" && device.GetDeviceFeatures().geometryShader ? G::Reuse :
            queueBytes && queueBytes<=limits.maxStorageBufferRange && queueBytes<=UINT32_MAX &&
            PT_QUEUE_GROUPS(pixels)<=limits.maxComputeWorkGroupCount[0] ? G::Continue : 0;
        if (active)
        {
            auto& current = *active->m_State;
            const auto& a = current.config.realtime;
            const auto& b = config.realtime;
            const bool sameLayout = !current.localSampling || (a.denoiser==b.denoiser && a.cellSizeMeters==b.cellSizeMeters &&
                a.coverageRadiusMeters==b.coverageRadiusMeters && a.lightsPerCell==b.lightsPerCell &&
                a.indirect==b.indirect && bool(a.maxHistoryFrames)==bool(b.maxHistoryFrames) &&
                (!config.RequestsSHaRC() || a.sharcLog2Entries==b.sharcLog2Entries) &&
                (!config.RequestsNRC() || (current.config.samplesPerPixel==config.samplesPerPixel &&
                a.trainingIterations==b.trainingIterations && a.trainingMaxBounces==b.trainingMaxBounces &&
                a.terminationThreshold==b.terminationThreshold)));
            if (current.device == &device && active->MatchesGeometry(scene) &&
                lightingViews == bool(current.localSampling && current.localSampling->exportLighting) &&
                bool(current.primary) == needsVisibility(current) &&
                (current.sharedPrimary ? current.sharedPrimary->mode : 0) == mode &&
                current.extent.width == device.GetRenderWidth() && current.extent.height == device.GetRenderHeight() &&
                current.config.mode == config.mode && current.config.memoryBudgetMiB == config.memoryBudgetMiB && sameLayout)
            {
                current.config = config;
                current.stats = {}; current.historyValid = false; current.sampleSequence = 0;
                error.clear();
                return true;
            }
        }
        candidate.reset(new VansPathTracer);
        auto& state = *candidate->m_State;
        state.device = &device; state.scene = &scene; state.config = config;
        state.sets.resize(device.GetConfiguredFramesInFlight());
        state.geometryRevision = scene.GetRayTracingGeometryRevision();
        if (vegetation)
        {
            if (vegetation->HasNonresidentGrass())
            {
                if (!updateGrass(true, error)) throw std::runtime_error(error);
                expanded = true;
                Require(!vegetation->HasNonresidentGrass(), "Some grass tiles are still unavailable");
            }
            state.vegetation = vegetation;
            state.vegetationRevision = vegetation->Revision();
        }
        state.extent = {device.GetRenderWidth(), device.GetRenderHeight()};
        std::vector<std::uint32_t> emitterData;
        std::vector<VansRayTracingMeshLayout> meshLayouts;
        std::vector<State::Surface> surfaces;
        state.PrepareGeometry(meshLayouts, surfaces);
        const auto& top = state.projection.transformRevision ? state.moving[0] : scene.GetRayTracingGeometry().slots[0];
        state.terrain = State::ActiveTerrain(scene);
        if (!state.terrain)
        {
            const auto* node = scene.GetTerrainRenderNode();
            Require(!node || !node->IsEnabled(), "Enabled terrain is missing its PT interaction source");
            state.fixedBytes += state.sets.size() * sizeof(TerrainInteractionParamsGPU);
        }
        Require((state.terrain || !surfaces.empty()) && top.instanceData.Rows().size() == surfaces.size(), "Path tracing requires ray-visible geometry");
        std::vector<VansMaterialTextureBinding> textures;
        std::unordered_map<const VansMaterial*, std::uint32_t> ranges;
        const auto budget = std::uint64_t(config.memoryBudgetMiB) << 20;
        for (std::size_t i = 0; i < surfaces.size(); ++i)
        {
            const auto& surface = surfaces[i];
            const auto* material = surface.material;
            const auto [range, inserted] = ranges.try_emplace(material, static_cast<std::uint32_t>(textures.size()));
            auto& instance = state.instanceData[i];
            instance.geometry.y = instance.geometry.w = 0u;
            instance.geometry.z = surface.flags | (range->second << PT_TEXTURE_SHIFT);
            if (surface.grass)
            {
                const auto* grass = static_cast<const VansGrassMaterial*>(material);
                if (inserted)
                    for (auto* texture : {grass->m_AlbedoTexture, grass->m_NormalTexture, grass->m_RoughnessTexture,
                        grass->m_TranslucencyTexture, grass->m_AOTexture}) textures.emplace_back(texture);
                instance.objectToWorld = glm::mat4(1.f);
                if (grass->m_NormalTexture != scene.GetTextureAsset("defaultNormal")) instance.geometry.z |= PT_NORMAL;
                continue;
            }
            const auto& layout = meshLayouts.at(instance.geometry.x);
            Require(layout.offsets.y != ~0u, "Path tracing needs a supported position stream");
            const auto& transform = top.instanceData.Rows().at(i).transform;
            instance.objectToWorld = glm::mat4(1.f);
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 4; ++col) instance.objectToWorld[col][row] = transform.matrix[row][col];
            if (!surface.placement)
            {
                const auto* node = surface.node ? surface.node : scene.GetRayTracingGeometry().instanceNodes.at(i);
                state.transformInstances[static_cast<std::uint32_t>(node->m_TransfromIndex)].push_back(i);
            }
            if (material && material->m_MaterialType == VAN_TRANSPARENT)
            {
                Require(layout.offsets.z != ~0u && layout.offsets.w != ~0u, "SimpleColor requires UVs and normals");
                const auto& simple = *static_cast<const VansTransparentMaterial*>(material);
                if (inserted)
                {
                    auto* shader = simple.GetPassShader(VansPass::FORWARD_TRANSPARENT);
                    auto* standard = VansShaderManager::Get().FindGraphicsShader("TransparentSimpleColor");
                    Require(shader && standard && (shader == standard || (shader->GetShaderBinaryHash() &&
                        shader->GetShaderBinaryHash() == standard->GetShaderBinaryHash())) &&
                        !simple.m_TransparentTextures.empty() && simple.m_TransparentTextures.front(),
                        "Path tracing needs a textured SimpleColor surface for ordinary transparency");
                    textures.emplace_back(simple.m_TransparentTextures.front());
                }
                instance.geometry.z |= PT_SIMPLE_COLOR | PT_UNLIT;
                continue;
            }
            Require(material, "Missing PT material");
            const VansTransmissionMaterial* glass = nullptr;
            const VansClothMaterial* cloth = nullptr;
            const VansSkinMaterial* skin = nullptr;
            const VansHairMaterial* hair = nullptr;
            const VansTexture* normal = nullptr;
            const bool emissive = material->m_MaterialType == VAN_EMISSIVE || material->m_MaterialType == VAN_PBR_EMISSIVE;
            switch (material->m_MaterialType)
            {
            case VAN_PBR:
            {
                const auto& pbr = *static_cast<const VansPBRMaterial*>(material);
                // GBuffer supplies the view-space refraction mask to DisplayPostProcess in both modes.
                if (!(surface.flags & PT_TREE) && pbr.m_AlphaTestEnabled) instance.geometry.z |= PT_ALPHA;
                normal = pbr.m_NormalTexture;
                break;
            }
            case VAN_EMISSIVE: instance.geometry.z |= PT_UNLIT; break;
            case VAN_PBR_EMISSIVE: normal = static_cast<const VansEmissiveMaterial*>(material)->m_NormalTexture; break;
            case VAN_PBR_TRANSMISSION:
                glass = static_cast<const VansTransmissionMaterial*>(material);
                normal = glass->m_NormalTexture;
                break;
            case VAN_CLOTH:
                Require(scene.LightingFeatures().cloth, "Cloth profile unavailable");
                cloth = static_cast<const VansClothMaterial*>(material);
                normal = cloth->m_NormalTexture;
                instance.geometry.z |= PT_CLOTH;
                break;
            case VAN_SKIN:
                Require(scene.LightingFeatures().skin, "Skin profile unavailable");
                skin = static_cast<const VansSkinMaterial*>(material);
                normal = skin->m_NormalTexture;
                instance.geometry.z |= PT_SKIN;
                state.hasSkin = true;
                break;
            case VAN_SUBSURFACE:
                Require(scene.LightingFeatures().subsurface, "Subsurface profile unavailable");
                normal = static_cast<const VansSubsurfaceMaterial*>(material)->m_NormalTexture;
                instance.geometry.z |= PT_SUBSURFACE;
                break;
            case VAN_HAIR:
                hair = static_cast<const VansHairMaterial*>(material);
                normal = hair->m_NormalTexture;
                instance.geometry.z |= PT_HAIR;
                state.hasHair = true;
                break;
            default: throw std::runtime_error("Path tracing encountered an unsupported material class");
            }
            const bool normalMapped = normal && normal != scene.GetTextureAsset("defaultNormal");
            Require(!(normalMapped || cloth || hair) || (layout.formats.z && layout.offsets.z != ~0u && layout.offsets.w != ~0u),
                "Path tracing normal map needs a UV, normal and tangent frame");
            const int index = material->GetGlobalMaterialIndex();
            Require(index >= 0 && index <= 0xffff, "Path tracing requires a published material in the supported range");
            if (inserted)
            {
                if (glass)
                {
                    for (int slot : {0, 1, 2, 3, 4, 7})
                    {
                        const int binding = scene.GetMaterialManager()->FindCustomTextureBindingIndex(*glass, slot);
                        if (binding < 0) textures.emplace_back(static_cast<VansTexture*>(scene.GetTextureAsset("defaultAlbedo")));
                        else textures.emplace_back(static_cast<std::uint32_t>(binding));
                    }
                }
                else if (hair)
                {
                    for (auto* texture : {hair->m_AlbedoTexture,hair->m_NormalTexture,hair->m_AlphaTexture,hair->m_RoughnessTexture,
                        hair->m_AOTexture,hair->m_FlowTexture ? hair->m_FlowTexture : hair->m_AOTexture})
                        textures.emplace_back(texture);
                }
                else if (cloth)
                {
                    const auto base = scene.GetMaterialManager()->GetPreparedClothTextureBase(*cloth);
                    Require(base.has_value(), "Cloth requires a published texture range");
                    textures.emplace_back(std::uint32_t(*base));
                    textures.emplace_back(std::uint32_t(*base + 1));
                    textures.emplace_back(cloth->m_OpacityTexture ? cloth->m_OpacityTexture : cloth->m_AoTexture);
                    textures.emplace_back(std::uint32_t(*base + 3));
                    textures.emplace_back(cloth->m_SheenMaskTexture);
                    textures.emplace_back(cloth->m_FiberDirectionTexture ? cloth->m_FiberDirectionTexture : cloth->m_AoTexture);
                    state.hasCloth = true;
                }
                else
                {
                    for (std::uint32_t k = 0; k < 5; ++k) textures.emplace_back(std::uint32_t(index) * 5u + k);
                    if (skin) textures.emplace_back(skin->m_ThicknessTexture);
                }
            }
            instance.geometry.y = static_cast<std::uint32_t>(index);
            if (normalMapped) instance.geometry.z |= PT_NORMAL;
            if (glass)
            {
                const auto& payload = glass->m_CustomMaterialPayload.values;
                Require(payload[7].x == 0.f, "Path tracing does not support unlit transmission");
                Require(payload[4].w == 0.f || payload[3].w >= .5f, "Participating glass requires a solid dielectric");
                state.hasGlass = true;
                instance.geometry.z |= PT_GLASS;
            }
            const auto triangleCount = surface.mesh->GetIndexCount() / 3u;
            if (emissive || (glass && glass->m_CustomMaterialPayload.values[6].w > 0.f))
            {
                Require((emitterData.size() + triangleCount) * sizeof(std::uint32_t) <= budget,
                    "Path tracing emissive triangle table exceeds the memory budget");
                instance.geometry.w = static_cast<std::uint32_t>(emitterData.size()) + 1u;
                emitterData.insert(emitterData.end(), triangleCount, static_cast<std::uint32_t>(i));
            }
        }
        if (state.terrain) state.PrepareTerrain(textures);
        for (const auto* node : scene.GetDecalRenderNodes())
        {
            Require(node && !node->m_UsesSplineDecalPass && !node->m_UsesRoadDecalPass &&
                node->m_Material && node->m_Material->m_MaterialType == VAN_DECAL,
                "Path tracing supports projected box decals only");
            const auto* material = node->m_Material;
            const auto [range, inserted] = ranges.try_emplace(material, static_cast<std::uint32_t>(textures.size()));
            if (inserted)
                for (int k = 0; k < 4; ++k)
                {
                    const int binding = scene.GetMaterialManager()->FindCustomTextureBindingIndex(*material, k);
                    Require(binding >= 0, "Missing decal texture binding");
                    textures.emplace_back(std::uint32_t(binding));
                }
            const auto slot = static_cast<std::uint32_t>(node->m_TransfromIndex);
            state.decalSlots.emplace(slot, state.decals.size());
            state.decals.push_back({node, material, slot, range->second});
        }
        const auto pageCount = (state.decals.size()+31)/32;
        state.fixedBytes += pageCount * sizeof(PTDecalPage) * state.sets.size();
        state.emitterCount = static_cast<std::uint32_t>(emitterData.size());
        for (auto& instance : state.instanceData) instance.toPrevious = glm::mat4(1.f);
        state.fixedBytes += std::uint64_t(state.extent.width) * state.extent.height * 3 * sizeof(glm::vec4) +
            state.sets.size() * (state.instanceData.size() * sizeof(PTInstanceGPU) + PTFrameBytes) +
            std::max<std::size_t>(16, meshLayouts.size() * sizeof(VansRayTracingMeshLayout)) +
            std::max<std::size_t>(16, emitterData.size() * sizeof(std::uint32_t));
        VkDeviceSize volumeBytes = (std::uint64_t(state.emitterCount)+VANS_LIGHT_COOKIE_COUNT)*sizeof(glm::vec4);
        VkDeviceSize cameraVolumeBytes = 0;
        const auto historyBytes = std::uint64_t(state.extent.width)*state.extent.height*sizeof(PTDIPixel);
        const auto replayBytes = config.realtime.UsesReplay() ? std::uint64_t(state.extent.width)*state.extent.height*12 : 0;
        const auto splitBytes = config.realtime.denoiser==VansPathDenoiser::Off ? 16ull :
            std::uint64_t(state.extent.width)*state.extent.height*config.samplesPerPixel*sizeof(unsigned);
        if (config.mode == VansRenderMode::PathTracing)
        {
            state.localSampling = std::make_unique<State::LocalSampling>(config.realtime);
            state.localSampling->exportLighting = lightingViews;
            if (UsesMotion(config.realtime))
                for (auto& stream : state.deformed)
                {
                    stream.previousBinding = static_cast<std::uint32_t>(state.vertexBindings.size());
                    meshLayouts[stream.meshIndex].formats.w = stream.previousBinding;
                    state.vertexBindings.emplace_back();
                }
            Require(historyBytes<=limits.maxStorageBufferRange,"DI history exceeds device buffer range");
            // 每列 64 段。当前源项和积分两段先合存 float4，扫描时原地改写为两个 half4。
            // 尺寸取内部渲染分辨率。高分辨率下控制列数，避免按最终输出放大三维缓冲。
            if (config.realtime.indirect==VansPathIndirect::PathTrace && config.realtime.denoiser!=VansPathDenoiser::Off)
            {
                auto& local = *state.localSampling;
                const unsigned tile = std::max({8u,(state.extent.width+191u)/192u,(state.extent.height+107u)/108u});
                const auto columns = ((state.extent.width+tile-1)/tile)*((state.extent.height+tile-1)/tile);
                cameraVolumeBytes = std::uint64_t(columns)*64*3*sizeof(glm::uvec2);
                Require(cameraVolumeBytes<=limits.maxStorageBufferRange,"PT camera volume exceeds device range");
                state.fixedBytes += cameraVolumeBytes;
                local.volumeTile = tile;
                if (needsVisibility(state))
                {
                    state.primary = std::make_unique<VansPathPrimary>();
                    for (const auto& surface : surfaces)
                    {
                        const auto* mesh = surface.mesh;
                        const bool rigid = !surface.node && !surface.placement && mesh->HasLocalBounds();
                        const auto center = rigid ? .5f*(mesh->GetLocalBoundsMin()+mesh->GetLocalBoundsMax()) : glm::vec3(0);
                        const auto radius = rigid ? mesh->GetLocalBoundsMax()-center : glm::vec3(-1);
                        state.primary->Append(surface.grass ? surface.grass->range.Indices() : mesh->GetIndexCount(),
                            center,rigid ? radius+.002f*(glm::abs(center)+radius)+.001f : radius);
                    }
                    state.fixedBytes += std::uint64_t(state.extent.width)*state.extent.height*VansPathPrimary::BytesPerPixel;
                }
            }
            if (config.RequestsRR())
            {
                Require(device.GetDeviceFeatures().shaderStorageImageWriteWithoutFormat,"RR needs storage image writes");
                state.fixedBytes += std::uint64_t(state.extent.width)*state.extent.height*(3*8+4);
            }
            if (config.realtime.denoiser==VansPathDenoiser::NRDRelax)
            {
                auto& relax = state.localSampling->relax;
                relax = std::make_unique<PTDenoiser>();
                state.fixedBytes += relax->Prepare(device,state.extent,unsigned(state.sets.size()));
            }
            if (lightingViews)
                state.fixedBytes += std::uint64_t(state.extent.width)*state.extent.height*16;
            state.fixedBytes += 2*(historyBytes+replayBytes) + state.sets.size() * (volumeBytes + sizeof(ReGIR_Parameters) + sizeof(PTDIFrame) +
                state.localSampling->grid.ProposalBytes());
            if (config.RequestsNRC() && !capabilities.nrcUnavailable)
            {
                VansRenderAABB bounds;
                for (const auto* node : scene.GetRayTracingGeometry().instanceNodes)
                    if (node && node->HasWorldBounds())
                    {
                        bounds.min = glm::min(bounds.min,node->GetWorldBounds().aabb.min);
                        bounds.max = glm::max(bounds.max,node->GetWorldBounds().aabb.max);
                    }
                auto& nrc = state.localSampling->nrc;
                nrc = std::make_unique<PTNrc>();
                state.nrcFailure = nrc->Open(device);
                if (state.nrcFailure) nrc.reset();
                else state.fixedBytes += nrc->Prepare(device,state.extent,bounds,config) + splitBytes + state.sets.size()*PTNrc::ConstantBytes;
            }
        }
        if (mode)
        {
            state.sharedPrimary = std::make_unique<G>();
            auto& path = *state.sharedPrimary;
            path.mode = mode;
            state.fixedBytes += queueBytes;
            if (mode==G::Reuse)
            {
                auto& manager = VansShaderManager::Get();
                path.standard = manager.FindGraphicsShader("Unlit");
                path.shader = manager.LoadBuiltInGraphicsInstance(MakePathGBufferEntry(),device.GetLogicDevice());
                Require(path.shader!=nullptr,"PT GBuffer shader unavailable");
                for (std::size_t i=0;i<surfaces.size() && i<(1u<<21);++i)
                {
                    const auto& surface = surfaces[i];
                    if (surface.placement || surface.grass || !surface.material || surface.material->m_MaterialType!=VAN_PBR ||
                        surface.mesh->GetIndexCount()/3u >= (1u<<22) ||
                        (state.instanceData[i].geometry.z & (((1u<<PT_TEXTURE_SHIFT)-1u) & ~PT_NORMAL))) continue;
                    const auto* node = surface.node ? surface.node : scene.GetRayTracingGeometry().instanceNodes.at(i);
                    path.draws.emplace(node->m_TransfromIndex,G::Entry{surface.mesh,static_cast<unsigned>(i),
                        surface.material->GetGlobalMaterialIndex(),surface.mesh->GetIndexCount()});
                }
            }
            VANS_LOG("[PT] GBuffer mode="<<mode<<" candidates="<<path.draws.size()<<" bytes="<<queueBytes);
        }
        const VkDeviceSize available = state.CheckBudget(volumeBytes);
        // 单样本 RR 复用相机雾阶段的首命中。保留几何缓存优先级，显存不足时沿用通用积分。
        bool visibleVolume = false;
        if (cameraVolumeBytes && config.RequestsRR() && !state.primary && !state.sharedPrimary)
        {
            const auto extra = FrontStorage(cameraVolumeBytes,pixels,available,limits.maxStorageBufferRange);
            if (extra)
            {
                visibleVolume = true;
                cameraVolumeBytes += extra;
                state.fixedBytes += extra;
            }
            else VANS_LOG("[PT] Visible camera volume skipped (buffer range or PT budget)");
        }
        if (mode==G::Continue)
            state.Allocate(state.sharedPrimary->queue,queueBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        if (state.primary)
        {
            state.Allocate(state.primary->layers,std::uint64_t(state.extent.width)*state.extent.height*8,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            Require(state.primary->Create(device.GetLogicDevice(),state.extent,state.terrainGrid.z*(state.terrainGrid.y/8+1)),
                "PT primary visibility allocation failed");
        }
        if (cameraVolumeBytes)
            state.Allocate(state.localSampling->cameraVolume,cameraVolumeBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        if (auto* cache = state.sharc.get())
        {
            for (unsigned i=0;i<3;++i)
                state.Allocate(cache->buffers[i],cache->entries*State::Sharc::stride[i],VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            state.Allocate(cache->buffers[3],16,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        }
        if (state.localSampling && state.localSampling->nrc)
        {
            state.localSampling->nrc->Allocate();
            state.Allocate(state.localSampling->lobeShare,splitBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        }
        if (state.localSampling && state.localSampling->relax) state.localSampling->relax->Allocate(device);
        Require(textures.size() <= MAX_BINDLESS_TEXTURES, "Path tracing material table exceeds the bindless texture limit");
        state.textures = scene.GetMaterialManager()->CreateBindlessTextureTable(textures);
        for (size_t i = 0; i < surfaces.size(); ++i)
            VansPathFrameGeometry::TrackMipSignals(*state.textures, state.instanceData[i].geometry);
        if (state.terrain)
        {
            const auto base = state.instanceData.back().geometry.z >> PT_TEXTURE_SHIFT;
            state.textures->TrackMipSignal(base);
            state.textures->TrackMipSignal(base + 1u);
            for (unsigned k = 0; k < state.terrainGrid.w; ++k)
                state.textures->TrackMipSignal(base + 2u + 3u * k);
        }
        state.decalPages.resize(pageCount);
        for (std::size_t i=0; i<state.sets.size(); ++i)
        {
            if (pageCount) state.Allocate(state.decalBuffers[i], pageCount * sizeof(PTDecalPage), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, state.decalPages.data());
            state.Allocate(state.instances[i], state.instanceData.size() * sizeof(PTInstanceGPU), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, state.instanceData.data());
            state.Allocate(state.parameters[i], PTFrameBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
            if (auto* local = state.localSampling.get())
            {
                auto& frame = local->frames[i];
                state.Allocate(frame.parameters,sizeof(ReGIR_Parameters),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,&local->grid.parameters);
                state.Allocate(frame.volumes,volumeBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                state.Allocate(frame.proposals,local->grid.ProposalBytes(),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                PTDIFrame empty{};
                state.Allocate(frame.reuse,sizeof(empty),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,&empty);
                if (state.sharc) state.Allocate(frame.neural,sizeof(State::SharcFrame),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
                if (local->nrc)
                {
                    state.Allocate(frame.neural,PTNrc::ConstantBytes,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
                    Require(frame.neural.PersistentMap(),"NRC uniform map failed");
                }
            }
        }
        if (state.localSampling)
        {
            for (auto& buffer : state.localSampling->history)
                state.Allocate(buffer,historyBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            if (replayBytes)
                for (auto& buffer : state.localSampling->replay)
                    state.Allocate(buffer,replayBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        }
        state.projection.uploadedInstances.fill(state.projection.instanceRevision);
        state.Allocate(state.meshLayouts, meshLayouts.size() * sizeof(VansRayTracingMeshLayout),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, meshLayouts.data());
        const std::uint32_t dummy = 0;
        state.Allocate(state.emitters, emitterData.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            emitterData.empty() ? &dummy : emitterData.data());
        state.Allocate(state.accumulation, std::uint64_t(state.extent.width) * state.extent.height * sizeof(glm::vec4),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        auto& maintenance = device.GetMaintenanceGraphicsCommandBuffer();
        if (config.RequestsRR())
        {
            auto& guides = state.localSampling->guides;
            for (unsigned i=0;i<guides.size();++i)
            {
                guides[i] = std::make_unique<VansTexture>();
                Require(guides[i]->InitTextureWithoutData(maintenance,state.extent.width,state.extent.height,1,
                    i==3 ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT,
                    VK_IMAGE_VIEW_TYPE_2D,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),"RR guide allocation failed");
            }
        }
        if (lightingViews)
            for (auto& view : state.localSampling->lighting)
            {
                view = std::make_unique<VansTexture>();
                Require(view->InitTextureWithoutData(maintenance,state.extent.width,state.extent.height,1,
                    VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_VIEW_TYPE_2D,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),
                    "Path lighting allocation failed");
            }
        state.normalDepth = std::make_unique<VansTexture>(); state.albedoRoughness = std::make_unique<VansTexture>();
        for (auto* guide : {state.normalDepth.get(), state.albedoRoughness.get()})
            Require(guide->InitTextureWithoutData(maintenance, state.extent.width, state.extent.height, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE), "Path tracing guide image allocation failed");
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        const auto binding = [&](std::uint32_t index, VkDescriptorType type, std::size_t count = 1)
        { bindings.push_back({index, type, static_cast<std::uint32_t>(count), VK_SHADER_STAGE_COMPUTE_BIT, nullptr}); };
        binding(0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR); binding(1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        binding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, std::max<std::size_t>(1, state.vertexBindings.size()));
        binding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, std::max<std::size_t>(1, state.indexBindings.size()));
        binding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        if (state.primary)
            for (unsigned i=2;i<=5;++i) bindings[i].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
        binding(6, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textures.size()); binding(7, VK_DESCRIPTOR_TYPE_SAMPLER, textures.size());
        binding(8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER); binding(9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER); binding(10, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        binding(11, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE); binding(12, VK_DESCRIPTOR_TYPE_SAMPLER); binding(13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(14, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); binding(15, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        binding(16, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(17, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(18, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(19, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(20, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        binding(21, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        binding(22, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(23, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        binding(24, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VANS_LIGHT_COOKIE_COUNT);
        binding(25, VK_DESCRIPTOR_TYPE_SAMPLER, VANS_LIGHT_COOKIE_COUNT);
        binding(26, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        binding(27, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        binding(28, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        for (unsigned i=29;i<=31;++i) binding(i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        if (state.localSampling)
        {
            for (unsigned i=32;i<=37;++i) binding(i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            binding(54,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
            binding(55,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
            binding(56,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            if (state.sharedPrimary)
            {
                if (state.sharedPrimary->mode==VansPathGBuffer::Continue)
                    binding(59,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                else
                {
                    binding(57,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
                    binding(58,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
                }
            }
            if (state.primary)
            {
                binding(57,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
                bindings.push_back({58,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr});
                binding(59,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                bindings.back().stageFlags |= VK_SHADER_STAGE_FRAGMENT_BIT;
            }
            for (unsigned i=0;i<PTDenoiser::Signals;++i) binding(PTDenoiser::Binding(i),VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
            if (state.localSampling->nrc)
            {
                for (unsigned i=45;i<=50;++i) binding(i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                binding(51,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
                binding(52,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            }
            else if (state.sharc)
            {
                for (unsigned i=45;i<=48;++i) binding(i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                binding(49,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            }
            else if (replayBytes)
            {
                binding(45,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                binding(46,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            }
        }
        // Only the PT layout has optional extension slots. Global and raster layouts stay unchanged.
        std::vector<VkDescriptorBindingFlags> flags(bindings.size());
        if (meshLayouts.empty()) flags[3] = flags[4] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        std::fill(flags.begin()+17,flags.end(),VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT);
        VkDescriptorSetLayoutBindingFlagsCreateInfo optional{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        optional.bindingCount = static_cast<std::uint32_t>(flags.size()); optional.pBindingFlags = flags.data();
        auto& native = device.GetLogicDevice();
        VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layout.pNext = &optional;
        layout.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        layout.bindingCount = static_cast<std::uint32_t>(bindings.size()); layout.pBindings = bindings.data();
        Require(vkCreateDescriptorSetLayout(native, &layout, nullptr, &state.layout) == VK_SUCCESS, "Path tracing descriptor layout failed");
        std::vector<VkDescriptorPoolSize> sizes;
        for (const auto& item : bindings)
        {
            auto found = std::find_if(sizes.begin(), sizes.end(), [&](const auto& size) { return size.type == item.descriptorType; });
            if (found == sizes.end()) sizes.push_back({item.descriptorType, item.descriptorCount * static_cast<std::uint32_t>(state.sets.size())});
            else found->descriptorCount += item.descriptorCount * static_cast<std::uint32_t>(state.sets.size());
        }
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        const auto deformSets = static_cast<std::uint32_t>(std::count_if(state.deformed.begin(), state.deformed.end(),
            [](const auto& mesh) { return !mesh.cloth; }) * state.VertexBanks()) + (state.terrain ? 1u : 0u);
        const auto grassSets = static_cast<std::uint32_t>(state.grassBatches.size());
        for (auto& size : sizes)
        {
            if (size.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) size.descriptorCount += 6 * (deformSets + grassSets);
            if (size.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) size.descriptorCount += grassSets;
        }
        pool.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        pool.maxSets = static_cast<std::uint32_t>(state.sets.size()) + deformSets + grassSets;
        pool.poolSizeCount = static_cast<std::uint32_t>(sizes.size()); pool.pPoolSizes = sizes.data();
        Require(vkCreateDescriptorPool(native, &pool, nullptr, &state.pool) == VK_SUCCESS, "Path tracing descriptor pool failed");
        std::array<VkDescriptorSetLayout, VansCommandRecordingConfig::MaximumFramesInFlight> layouts;
        layouts.fill(state.layout);
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = state.pool; allocate.descriptorSetCount = static_cast<std::uint32_t>(state.sets.size()); allocate.pSetLayouts = layouts.data();
        Require(vkAllocateDescriptorSets(native, &allocate, state.sets.data()) == VK_SUCCESS, "Path tracing descriptor sets failed");
        state.PrepareDeformation(std::any_of(state.deformed.begin(), state.deformed.end(),
            [](const auto& stream) { return !stream.cloth; }));
        const auto createPipeline = [&](VansShaderEntry entry) {
            auto shader = VansShaderManager::Get().LoadBuiltInComputeInstance(std::move(entry), native);
            Require(bool(shader), "Path tracing shader could not be loaded through the engine artifact cache");
            shader->GetComputePipeline(native, {state.layout, scene.GetGlobalDescriptorSetLayout()});
            return shader;
        };
        const auto load = [&](VansPathTracingProgram program) {
            using PT = VansPathTracingProgram;
            auto entry = state.sharedPrimary && (program==PT::Realtime || program==PT::RealtimeCloth) ?
                MakeGBufferIntegrator(program==PT::RealtimeCloth,state.sharedPrimary->mode==VansPathGBuffer::Continue) :
                state.primary && (program==PT::Realtime || program==PT::RealtimeCloth) ?
                MakePrimaryIntegrator(program==PT::RealtimeCloth) : MakePathTracingShaderEntry(program);
            return createPipeline(std::move(entry));
        };
        if (auto* work = state.sharedPrimary.get(); work && work->mode==VansPathGBuffer::Continue)
        {
            work->resume = createPipeline(MakePathQueueStage(PTQueueStage::Resume,state.hasCloth));
            work->resolve = createPipeline(MakePathQueueStage(PTQueueStage::Resolve,state.hasCloth));
        }
        using Program = VansPathTracingProgram;
        state.lightPower = load(state.localSampling ? Program::LocalPower : Program::LightPower);
        if (auto* local = state.localSampling.get())
        {
            local->build = load(Program::ReGIR);
            // 切换单帧样本数可复用当前布局。和体积缓冲一起准备，首次出现雾时无需编译。
            if (visibleVolume)
            {
                local->volumeShader = load(state.hasCloth ? Program::VisibleCameraVolumeCloth : Program::VisibleCameraVolume);
                local->frontIntegrator = load(state.hasCloth ? Program::VisibleRealtimeCloth : Program::VisibleRealtime);
            }
            else if (local->volumeTile)
                local->volumeShader = load(state.hasCloth ? Program::CameraVolumeCloth : Program::CameraVolume);
        }
        if (state.sharc)
        {
            state.sharc->update = load(state.hasCloth ? Program::SharcUpdateCloth : Program::SharcUpdate);
            state.sharc->resolve = load(Program::SharcResolve);
        }
        state.shader = load(state.sharc ? (state.hasCloth ? Program::SharcQueryCloth : Program::SharcQuery)
            : state.localSampling && state.localSampling->nrc ? (state.hasCloth ? Program::NeuralCloth : Program::Neural)
            : state.localSampling && replayBytes ? (state.hasCloth ? Program::ReplayCloth : Program::Replay)
            : state.localSampling ? (state.hasCloth ? Program::RealtimeCloth : Program::Realtime)
            : (state.hasCloth ? Program::ReferenceCloth : Program::Reference));
        if (!state.terrain)
        {
            // Same disabled std140 data as VansTerrain. Immutable for the lifetime of this PT state.
            const TerrainInteractionParamsGPU neutral{};
            static_assert(sizeof(neutral) == 80 && alignof(TerrainInteractionParamsGPU) == 16);
            for (std::size_t i = 0; i < state.sets.size(); ++i)
                state.Allocate(state.neutralInteraction[i], sizeof(neutral), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &neutral);
        }
        error.clear();
        active = std::move(candidate);
        return true;
    }
    catch (const std::exception& failure)
    {
        error = failure.what();
        device.WaitForIdle();
        if (expanded && !active)
        {
            candidate.reset();
            std::string reason;
            if (!updateGrass(false, reason)) error += ". Failed to restore raster grass residency: " + reason;
        }
        return false;
    }
}

bool VansPathTracer::Record(VansVKCommandBuffer& command, std::uint32_t slot,
    const VansRenderSceneFrameSnapshot& source, const VansCameraDataGPU& camera, const VansTemporalJitter* jitter,
    const std::vector<VkDescriptorImageInfo>& cookies, VansVKImage& output, bool resetHistory, std::string& error,
    VansVKImage* material, VansVKImage* positionDepth)
{
    auto& state = *m_State;
    try
    {
        Require(slot < state.sets.size() && !state.recorded, "Invalid path tracing frame ownership");
        CheckFog(source.worldFog);
        state.pendingFog = source.worldFog;
        const bool fogChanged = state.acceptedFog != state.pendingFog;
        Require(MatchesGeometry(*state.scene),
            "Path tracing scene topology changed; resource projection must be rebuilt at a maintenance boundary");
        Require(output.GetImageDimension().width == state.extent.width && output.GetImageDimension().height == state.extent.height,
            "Path tracing extent changed; resource projection must be rebuilt");
        auto& native = state.device->GetLogicDevice();
        const auto& geometry = state.scene->GetRayTracingGeometry();
        const bool clearMotion = !state.movingSurfaces.empty();
        for (auto index : state.movingSurfaces) state.instanceData[index].toPrevious = glm::mat4(1.f);
        state.movingSurfaces.clear();
        state.RecordStaticGrass(command, slot);
        const bool poseChanged = state.RecordDeformation(command, slot, source);
        const auto terrainUpdate = state.RecordTerrain(command, slot, source, camera);
        bool terrainContentChanged = terrainUpdate == State::TerrainChange::Content;
        VansTerrain::InteractionView interaction{};
        const auto& w = source.surfaceWeather;
        const bool wet = state.terrain && (w.filmWetness > 0.f || w.puddleFill > 0.f);
        const bool ripples = wet && w.puddleFill > 0.f && w.enabled && w.normalizedIntensity > 0.f && state.scene->GetRainRenderSystem();
        if (state.terrain)
        {
            interaction = state.terrain->GetInteractionView(slot);
            terrainContentChanged |= state.interactionIdentity != interaction.identity;
            state.interactionIdentity = interaction.identity;
            // Project passes can overwrite a single physical slot without replacing its view.
            for (const auto& read : state.terrain->InteractionReadResources())
                for (const auto& access : state.device->ProjectRenderPassRuntime().RecordedResources())
                    terrainContentChanged |= access.write && access.physical == read.physical;
            std::array<glm::vec4,5> weather{};
            weather[0] = {state.terrain->GetAmbientOcclusionFloor(),w.filmWetness,w.puddleFill,0.f};
            if (wet) weather[1] = {w.wetAlbedoScale,w.wetRoughness,w.puddleRoughness,w.puddleFresnel0};
            if (w.puddleFill > 0.f)
            {
                weather[2] = {w.puddleScaleMeters,w.puddleDetailScale,w.puddleThreshold,w.puddleSoftness};
                weather[3] = {w.puddleStrength,w.puddleSeed,0.f,0.f};
            }
            if (ripples) weather[4] = {w.rippleScaleMeters,w.rippleStrength,w.normalizedIntensity,w.visualTimeSeconds};
            terrainContentChanged |= weather != state.terrainWeather;
            state.terrainWeather = weather;
        }
        const bool terrainChanged = terrainContentChanged || terrainUpdate == State::TerrainChange::CameraDetail;
        bool transformsChanged = false, receiverChanged = false, projectionChanged = !state.historyValid;
        source.transforms.ForEachChangedPage(state.acceptedTransforms,
            [&](std::size_t first, const VansRenderTransformFrameData* transforms, std::size_t count)
            {
                for (std::size_t i = 0; i < count; ++i)
                {
                    const auto& t = transforms[i];
                    const auto found = state.transformInstances.find(t.transformSlot);
                    if (found == state.transformInstances.end())
                    {
                        if (state.decals.empty()) continue;
                        if (const auto it = state.decalSlots.find(t.transformSlot); it != state.decalSlots.end())
                        {
                            auto& d = state.decals[it->second];
                            const auto* old = first+i < state.acceptedTransforms.size() ? &std::as_const(state.acceptedTransforms)[first+i] : nullptr;
                            projectionChanged |= d.frameIndex != first+i || !old || old->modelMatrix != t.modelMatrix ||
                                old->position.w != t.position.w || old->scale.w != t.scale.w;
                            d.frameIndex = first+i;
                        }
                        continue;
                    }
                    for (auto index : found->second)
                    {
                        auto& data = state.instanceData[index];
                        if (!state.decals.empty() && !data.geometry.w && !(data.geometry.z & (PT_GLASS | PT_CLOTH | PT_HAIR | PT_UNLIT)))
                        {
                            const auto packed = (data.geometry.y & 0xffffu) | (std::uint32_t(t.position.w) << 16u);
                            receiverChanged |= packed != data.geometry.y;
                            data.geometry.y = packed;
                        }
                        if (!state.projection.replay && data.objectToWorld == t.modelMatrix) continue;
                        if (state.localSampling && state.historyValid && data.toPrevious[3][3] > 0.f)
                        {
                            data.toPrevious = std::abs(glm::determinant(t.modelMatrix)) > 1e-12f ?
                                data.objectToWorld * glm::inverse(t.modelMatrix) : glm::mat4(0.f);
                            state.movingSurfaces.push_back(index);
                        }
                        data.objectToWorld = t.modelMatrix;
                        for (auto& local : state.moving)
                        {
                            if (local.instanceData.Rows().empty()) local.instanceData.Assign(geometry.slots[0].instanceData.Rows());
                            local.instanceData.SetTransform(index, VansRayTracingTopLevel::Transform(t.modelMatrix));
                        }
                        transformsChanged = true;
                    }
                }
            });
        const bool pbrChanged = source.materials.pbr.bytes != state.acceptedMaterials;
        const bool decalsChanged = state.UpdateDecals(source, slot, projectionChanged);
        state.pendingCustom = (state.hasGlass || !state.decals.empty()) ? source.materials.custom.bytes : nullptr;
        const bool customChanged = state.pendingCustom != state.acceptedCustom;
        state.pendingClothRevision = state.hasCloth ? source.materials.clothLightingRevision : 0;
        state.pendingLeaves = state.hasLeaves ? source.materials.treeLeaf.bytes : nullptr;
        state.pendingSkin = state.hasSkin ? source.materials.skin.bytes : nullptr;
        Require(!state.hasSkin || state.pendingSkin, "Missing published skin parameters");
        state.pendingHair = state.hasHair ? source.materials.hair.bytes : nullptr;
        Require(!state.hasHair || state.pendingHair, "Missing published hair parameters");
        Require(!state.hasLeaves || state.pendingLeaves, "Missing published tree leaf parameters");
        bool grassChanged = false;
        for (const auto& grass : state.grassBatches)
        {
            const auto& params = static_cast<const VansGrassMaterial*>(grass.part.material)->m_GrassParams;
            auto& geometry = state.instanceData[grass.instance].geometry;
            const auto normal = glm::packHalf2x16({params.normalStrength, params.transmissionStrength});
            const auto diffuse = glm::packHalf2x16({params.aoStrength, params.indirectDiffuseStrength});
            if (geometry.y == normal && geometry.w == diffuse) continue;
            geometry.y = normal; geometry.w = diffuse; grassChanged = true;
        }
        const bool materialsChanged = decalsChanged || receiverChanged || grassChanged || pbrChanged || customChanged || state.pendingLeaves != state.acceptedLeaves ||
            state.pendingSkin != state.acceptedSkin || state.pendingHair != state.acceptedHair ||
            state.pendingClothRevision != state.acceptedClothRevision;
        state.projection.Prepare(transformsChanged || receiverChanged || grassChanged || clearMotion || !state.movingSurfaces.empty(),
            transformsChanged || poseChanged || (state.terrain && !state.terrainBuilt));
        if (state.projection.uploadedInstances[slot] != state.projection.instanceRevision)
        {
            Require(state.instances[slot].SetBufferData(state.instanceData.data(), 0, state.instanceData.size() * sizeof(PTInstanceGPU)),
                "Path tracing per-slot instance upload failed");
            state.projection.uploadedInstances[slot] = state.projection.instanceRevision;
        }
        if (state.projection.NeedsBuild(slot))
        {
            auto& local = state.moving[slot];
            local.Record(*state.device, command, slot, state.projection.submittedTransforms[slot] != 0);
        }
        state.pendingLights.Project(source.light, cookies,
            state.config.mode == VansRenderMode::PathTracing ? &source.punctualShadow : nullptr);
        const auto& lights = state.pendingLights.lights;
        const auto rectLayers = state.pendingLights.rectLayers;
        auto* materials = state.scene->GetMaterialManager();
        Require(materials->ApplyBindlessTextureView(*state.textures,native,state.sets[slot],state.replicas[slot],6,7),
            "Path tracing texture descriptor projection failed");
        // A mip transition invalidates the exact reference sum and light distribution.
        // The table also promotes visibility and emitter mip changes to signal changes.
        const bool texturesChanged = state.replicas[slot]->Revision() != state.acceptedTextureRevision;
        const bool contentChanged = state.replicas[slot]->ContentRevision() != state.acceptedContentRevision;
        const auto& videos = *state.scene->GetVideoManager();
        const auto& uploads = videos.RecordedUploads();
        const bool videoChanged = std::any_of(uploads.begin(),uploads.end(),[&](const auto& upload) {
            if (upload.result.radianceChange <= 0.f) return false;
            if (upload.result.arrayLayers & rectLayers) return true;
            auto* video = videos.GetByRuntimeIndex(upload.videoRuntimeIndex);
            if (materials->BindlessTextureViewSamplesImage(*state.textures, video->GetImageView())) return true;
            return std::any_of(lights.begin(),lights.end(),[&](const auto& light) {
                return light.parameters.z > 0.f && cookies[static_cast<unsigned>(light.parameters.z)-1].imageView == video->GetImageView();
            });
        });
        state.pendingViewProjection = camera.unjitteredViewProjectionMatrix;
        state.pendingMaterials = source.materials.pbr.bytes;
        state.pendingSceneEpoch = source.sceneEpoch;
        state.pendingSky = state.scene->GetSkyLighting().ContentIdentity();
        state.pendingSkyScale = source.light.skyLighting.radianceScale;
        state.pendingTransforms = source.transforms;
        const bool sameLights = state.pendingLights.SameSignal(state.acceptedLights);
        const bool resetDenoiser = !state.historyValid || fogChanged || materialsChanged || !sameLights || videoChanged ||
            contentChanged || state.pendingSceneEpoch != state.acceptedSceneEpoch ||
            state.pendingSky != state.acceptedSky || state.pendingSkyScale != state.acceptedSkyScale;
        const bool lightingChanged = resetDenoiser || transformsChanged || poseChanged || terrainChanged;
        if (lightingChanged || texturesChanged) state.powerReady.fill(false);
        const bool resetView = resetHistory ||
            std::memcmp(&state.pendingViewProjection, &state.acceptedViewProjection, sizeof(glm::mat4)) != 0;
        const bool reset = resetView || lightingChanged || texturesChanged;
        auto* local = state.localSampling.get();
        const auto accumulated = reset || local ? 0u : state.stats.accumulatedSamples;
        auto samples = state.config.samplesPerPixel;
        if (!local && state.config.targetSamples) samples = std::min(samples, state.config.targetSamples > accumulated ?
            state.config.targetSamples - accumulated : 0u);
        Require(accumulated <= UINT32_MAX - samples, "Path tracing accumulation sample counter exhausted");
        state.pendingSequence = reset && !local ? 0u : state.sampleSequence;
        state.pendingSamples = accumulated + samples;
        state.pendingFrameSpp = samples;
        PTFrameGPU params{};
        params.inverseViewProjection = VansPathFarPlane(camera.unjitteredViewProjectionMatrix);
        params.camera = camera.cameraPosition;
        params.extent = {state.extent.width, state.extent.height, static_cast<std::uint32_t>(state.instanceData.size()),
            static_cast<std::uint32_t>(lights.size())};
        params.sampling = {samples, accumulated, state.config.seed, state.pendingLights.localBegin};
        params.sequence = {std::uint32_t(state.pendingSequence), std::uint32_t(state.pendingSequence >> 32),
            state.hasGlass ? 1u : 0u, static_cast<std::uint32_t>(state.decalPages.size())};
        const auto skyStart = params.extent.w + state.emitterCount;
        params.path = {state.config.maxBounces, state.config.rrStartBounce, skyStart + PT_SKY_CELLS, skyStart};
        params.sky.x = source.light.skyLighting.radianceScale;
        if (source.worldFog)
        {
            const auto& volumes = source.worldFog->volumes;
            params.sky.y = float(volumes.size());
            params.sky.z = resetView || resetDenoiser || terrainChanged ? 0.f : float(state.config.realtime.maxHistoryFrames);
            params.sky.w = transformsChanged || poseChanged ? 1.f : 0.f;
            if (state.uploadedFog[slot] != source.worldFog)
            {
                Require(state.parameters[slot].SetBufferData(volumes.data(), sizeof(params), volumes.size()*sizeof(VansWorldFogVolume)),
                    "Path tracing fog upload failed");
                state.uploadedFog[slot] = source.worldFog;
            }
        }
        if (state.terrain)
        {
            params.terrain = state.terrainGrid;
            params.ground = {state.terrain->GetTerrainSize(), state.terrain->GetAmbientOcclusionFloor(), wet ? 1.f : 0.f, ripples ? 1.f : 0.f};
            const auto& layers = state.terrain->GetAssetSnapshot()->layers;
            for (std::size_t i=0; i<layers.size(); ++i) params.tiling[i/4][i%4] = layers[i].tiling;
        }
        Require(state.parameters[slot].SetBufferData(&params, 0, sizeof(params)), "Path tracing frame parameter upload failed");
        const PTLightGPU dummy{};
        // Append the last submitted analytic table only when it differs. Both
        // epochs stay in the current frame slot, even with one frame in flight.
        const bool reuseDI = local && state.historyValid && !resetHistory &&
            state.pendingSceneEpoch==state.acceptedSceneEpoch && !materialsChanged &&
            !contentChanged && !terrainChanged && !fogChanged && !videoChanged &&
            state.pendingSky==state.acceptedSky && state.pendingSkyScale==state.acceptedSkyScale &&
            state.pendingLights.cookieRevision==state.acceptedLights.cookieRevision;
        const bool oldTable = reuseDI && state.config.realtime.maxHistoryFrames &&
            !sameLights && !lights.empty() && !state.acceptedLights.lights.empty();
        const auto* upload = &lights;
        if (oldTable)
        {
            auto& staging = local->lightUpload;
            const auto& old = state.acceptedLights.lights;
            staging.clear();
            staging.reserve(lights.size()+old.size());
            staging.insert(staging.end(),lights.begin(),lights.end());
            staging.insert(staging.end(),old.begin(),old.end());
            upload = &staging;
        }
        const auto bytes = std::max<std::size_t>(1, upload->size()) * sizeof(PTLightGPU);
        const auto distributionBytes = params.path.z * sizeof(float);
        Require(state.fixedBytes + state.sets.size() * (bytes + distributionBytes) <= (std::uint64_t(state.config.memoryBudgetMiB) << 20),
            "Path tracing light distribution exceeds the memory budget");
        if (state.lightCdf[slot].GetBufferSize() < distributionBytes)
        {
            state.lightCdf[slot].DestroyVulkanBuffer(native);
            state.Allocate(state.lightCdf[slot], distributionBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            state.powerReady[slot] = false;
        }
        const auto* lightData = upload->empty() ? &dummy : upload->data();
        if (state.lights[slot].GetBufferSize() < bytes)
        {
            state.lights[slot].DestroyVulkanBuffer(native);
            state.Allocate(state.lights[slot], bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, lightData);
        }
        else Require(state.lights[slot].SetBufferData(lightData, 0, bytes), "Path tracing light upload failed");
        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorBufferInfo> buffers;
        std::vector<VkDescriptorImageInfo> images;
        auto* relax = local ? local->relax.get() : nullptr;
        auto* nrc = local ? local->nrc.get() : nullptr;
        const bool reconstruction = state.config.RequestsRR();
        const bool cameraVolume = local && local->volumeTile && params.sky.y>0 && samples==1;
        // 无雾帧或切换到多样本时不得消费上一帧的首命中记录。
        const bool reuseFront = cameraVolume && local->frontIntegrator;
        auto& integrator = reuseFront ? *local->frontIntegrator : *state.shader;
        const unsigned signalCount = relax ? PTDenoiser::Signals : reconstruction ? unsigned(local->guides.size()) : 0;
        writes.reserve(22 + (state.terrain ? 4 : 0) + (local ? 6 : 0) + signalCount);
        buffers.reserve(local ? 26 : 9); images.reserve(10+signalCount);
        const auto* shared = state.sharedPrimary.get();
        const auto* continuation = shared && shared->mode==VansPathGBuffer::Continue ? shared : nullptr;
        const unsigned sharedMode = shared && jitter && jitter->valid && samples==1 &&
            (shared->mode==VansPathGBuffer::Continue || (material && positionDepth)) ?
            shared->mode : 0;
        const bool rasterPrimary = state.primary && jitter && jitter->valid && samples==1;
        const auto write = [&](std::uint32_t binding, VkDescriptorType type, std::uint32_t count = 1) -> VkWriteDescriptorSet&
        {
            VkWriteDescriptorSet descriptor{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            descriptor.dstSet = state.sets[slot]; descriptor.dstBinding = binding;
            descriptor.descriptorType = type; descriptor.descriptorCount = count;
            writes.push_back(descriptor); return writes.back();
        };
        const auto buffer = [&](std::uint32_t binding, const VansVKBuffer& resource, VkDescriptorType type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
        {
            buffers.push_back(BufferInfo(resource)); write(binding, type).pBufferInfo = &buffers.back();
        };
        const auto image = [&](std::uint32_t binding, VansVKImage& resource, VkDescriptorType type, VkImageLayout layout)
        {
            images.push_back({resource.GetSampler(), resource.GetImageView(), layout});
            write(binding, type).pImageInfo = &images.back();
        };
        const auto top = state.projection.transformRevision ? state.moving[slot].top : geometry.slots[slot].top;
        VkWriteDescriptorSetAccelerationStructureKHR acceleration{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        acceleration.accelerationStructureCount = 1; acceleration.pAccelerationStructures = &top;
        write(0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR).pNext = &acceleration;
        buffer(1, state.parameters[slot], VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        buffer(2, state.instances[slot]); buffer(5, state.meshLayouts); buffer(8, state.lights[slot]); buffer(9, state.accumulation); buffer(13, state.emitters);
        buffer(16, state.lightCdf[slot]);
        if (local)
        {
            auto& frame = local->frames[slot];
            auto& common = local->grid.parameters.commonParams;
            common.numRegirBuildSamples = state.config.realtime.buildCandidates;
            common.centerX = params.camera.x; common.centerY = params.camera.y; common.centerZ = params.camera.z;
            Require(frame.parameters.SetBufferData(&common,0,sizeof(common)), "ReGIR camera upload failed");
            buffer(32,frame.parameters); buffer(33,frame.volumes); buffer(34,frame.proposals);
            PTDIFrame di{};
            di.diagnostics.y = oldTable ? 1u : 0u;
            di.previousVP = state.acceptedViewProjection;
            di.currentVP = state.pendingViewProjection;
            if (continuation) buffer(59,continuation->queue);
            if (sharedMode)
            {
                di.diagnostics.z = sharedMode;
                if (sharedMode==VansPathGBuffer::Reuse)
                {
                    image(57,*material,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    image(58,*positionDepth,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }
            }
            if (rasterPrimary)
            {
                di.diagnostics.z = 1;
                image(57,state.primary->visibility,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                if (state.terrain) buffer(58,state.terrainBoxes);
                buffer(59,state.primary->layers);
            }
            // Raster moves the projection. The matching ray moves oppositely in pixel space.
            if (jitter) di.cameraSample = glm::vec4(glm::vec2(.5f)-jitter->framebufferPixels,1.f,0.f);
            di.cameraSample.w = reconstruction ? 1.f : 0.f;
            if (local->lighting[0])
            {
                di.diagnostics.x = local->exportLighting;
                for (unsigned i=0;i<local->lighting.size();++i)
                    image(54+i,local->lighting[i]->GetImage(),VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,VK_IMAGE_LAYOUT_GENERAL);
            }
            if (local->volumeTile) buffer(56,local->cameraVolume);
            if (cameraVolume)
            {
                float reach = 0;
                for (const auto& v : source.worldFog->volumes)
                    reach = std::max(reach, v.extinctionAnisotropyCloudPadding.w>0 ?
                        v.lightingAndDistanceFade.z : v.lightingAndDistanceFade.w);
                di.volumeTile = local->volumeTile;
                di.volumeReach = std::max(.001f,reach);
                // Reproject local scattering across camera-driven tessellation and
                // mip residency updates. Content changes still reset the history.
                if (!resetHistory && !resetDenoiser && !terrainContentChanged)
                    di.diagnostics.w = state.config.realtime.maxHistoryFrames;
            }
            di.forward = glm::vec4(-glm::vec3(camera.inverseViewMatrix[2]),relax ? 1.f : 0.f);
            if (!state.historyValid || resetHistory) di.previousVP = di.currentVP;
            di.previousCamera = local->acceptedCamera;
            di.previousCamera.w = lightingChanged ? 0.f : 1.f;
            const auto& c = state.config.realtime;
            di.counts = {c.localSamples,c.spatialSamples,reuseDI ? c.maxHistoryFrames : 0u,
                static_cast<unsigned>(state.acceptedLights.lights.size())};
            di.thresholds = {c.relativeDepthTolerance,c.normalThresholdCos,float(c.spatialRadiusPixels),float(c.environmentSamples)};
            local->pendingCamera = params.camera;
            local->remap.clear();
            if (di.counts.z) state.pendingLights.Remap(state.acceptedLights,local->remap);
            Require(local->remap.size()<=VANS_LIGHT_COOKIE_COUNT,"DI light translation exceeds the scene capacity");
            std::copy(local->remap.begin(),local->remap.end(),di.remap);
            if (oldTable)
            {
                // Conservative influence bounds for emitters that survived the
                // remap. Insertions and removals already have zero cross weight.
                di.changedMin = glm::vec4(1e30f);
                di.changedMax = glm::vec4(-1e30f);
                const auto include = [&](const PTLightGPU& light) {
                    const auto type = light.positionType.w;
                    const float radius = type==1.f || type==2.f ? light.radianceRange.w : 1e30f;
                    di.changedMin = glm::min(di.changedMin,light.positionType-radius);
                    di.changedMax = glm::max(di.changedMax,light.positionType+radius);
                };
                for (std::size_t i=0; i<lights.size(); ++i)
                {
                    const auto prev = di.remap[i].x;
                    if (prev<0) continue;
                    const auto& old = state.acceptedLights.lights[prev];
                    if (!std::memcmp(&lights[i],&old,sizeof(old))) continue;
                    include(old);
                    include(lights[i]);
                }
            }
            Require(frame.reuse.SetBufferData(&di,0,offsetof(PTDIFrame,remap)+local->remap.size()*sizeof(glm::ivec2)),
                "ReSTIR DI frame upload failed");
            buffer(35,frame.reuse); buffer(36,local->history[local->previous]); buffer(37,local->history[1-local->previous]);
            for (unsigned i=0;i<signalCount;++i)
                image(PTDenoiser::Binding(i),relax ? relax->Signal(i) : local->guides[i]->GetImage(),
                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,VK_IMAGE_LAYOUT_GENERAL);
            if (nrc)
            {
                for (unsigned i=0;i<nrc->buffers.size();++i)
                    write(45+i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &nrc->buffers[i];
                buffer(51,local->frames[slot].neural,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
                buffer(52,local->lobeShare);
            }
            else if (state.sharc)
            {
                State::SharcFrame data{glm::vec4(glm::vec3(params.camera),c.sharcScale),
                    glm::uvec4(state.sharc->entries,c.sharcDownscale,c.sharcFrames,c.sharcStale)};
                auto& constants = local->frames[slot].neural;
                Require(constants.SetBufferData(&data,0,sizeof(data)),"SHaRC constants upload failed");
                for (unsigned i=0;i<4;++i) buffer(45+i,state.sharc->buffers[i]);
                buffer(49,constants,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            }
            else if (c.UsesReplay())
            {
                buffer(45,local->replay[local->previous]);
                buffer(46,local->replay[1-local->previous]);
            }
        }
        auto& profiles = *state.scene->GetIESProfileManager();
        const VkDescriptorImageInfo ies{profiles.GetIESProfileTexture().GetSampler(),
            profiles.GetIESProfileArrayView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        write(26,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER).pImageInfo = &ies;
        if (rectLayers)
        {
            auto* array = state.scene->GetRectLightRenderResources().EmissiveArray();
            Require(array, "Missing scene rect light emission array");
            image(27,array->GetImage(),VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        for (const auto& light : lights)
        {
            if (light.parameters.z == 0.f) continue;
            const auto index = std::uint32_t(light.parameters.z)-1u;
            auto& texture = write(24,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
            texture.dstArrayElement = index; texture.pImageInfo = &cookies[index];
            auto& sampler = write(25,VK_DESCRIPTOR_TYPE_SAMPLER);
            sampler.dstArrayElement = index; sampler.pImageInfo = &cookies[index];
        }
        if (!state.decalPages.empty()) buffer(18, state.decalBuffers[slot]);
        if (state.terrain) buffer(19, state.terrainHeights);
        VkDescriptorBufferInfo hair{};
        if (state.hasHair)
        {
            hair = state.scene->GetMaterialManager()->HairMaterialBinding(slot);
            write(23,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &hair;
        }
        if (!state.vertexBindings.empty())
        {
            write(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(state.vertexBindings.size())).pBufferInfo = state.vertexBindings.data();
            write(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(state.indexBindings.size())).pBufferInfo = state.indexBindings.data();
        }
        image(10, output, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_IMAGE_LAYOUT_GENERAL);
        image(11, state.scene->GetSkyLighting().Radiance()->GetImage(), VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        image(12, state.scene->GetSkyLighting().Radiance()->GetImage(), VK_DESCRIPTOR_TYPE_SAMPLER, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        image(14, state.normalDepth->GetImage(), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_IMAGE_LAYOUT_GENERAL);
        image(15, state.albedoRoughness->GetImage(), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_IMAGE_LAYOUT_GENERAL);
        // Terrain and PT have different pool flags. Bind the same views directly.
        if (!state.terrain) interaction.parameters = BufferInfo(state.neutralInteraction[slot]);
        Require(interaction.parameters.buffer && interaction.parameters.offset == 0 &&
            interaction.parameters.range == sizeof(TerrainInteractionParamsGPU), "Invalid PT terrain interaction UBO");
        write(28,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER).pBufferInfo = &interaction.parameters;
        if (state.terrain)
            for (unsigned i=0;i<3;++i)
                write(29+i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER).pImageInfo = &interaction.textures[i];
        VkCopyDescriptorSet copies[4];
        std::uint32_t count = 0;
        const auto borrow = [&](std::uint32_t src, std::uint32_t dst) {
            copies[count++] = {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, state.scene->GetGlobalDescriptorSet(),
                src, 0, state.sets[slot], dst, 0, 1};
        };
        if (state.hasLeaves) borrow(GLOBAL_BINDING_TREE_LEAF_MATERIAL_SSBO, 17);
        if (state.hasSkin) borrow(GLOBAL_BINDING_SKIN_MATERIAL_SSBO, 22);
        if (wet || state.scene->GetRainRenderSystem()) borrow(GLOBAL_BINDING_SURFACE_WEATHER_FRAME_UBO, 20);
        if (ripples) borrow(GLOBAL_BINDING_SURFACE_WEATHER_RIPPLE, 21);
        vkUpdateDescriptorSets(native, static_cast<std::uint32_t>(writes.size()), writes.data(), count, copies);
        const auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        std::vector<VkImageMemoryBarrier> barriers;
        const auto transition = [&](VansVKImage& resource)
        {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.oldLayout = resource.GetImageLayout(); barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = resource.GetImage(); barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barriers.push_back(barrier); resource.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        };
        if (reconstruction)
        {
            local->guideLayouts.Begin(local->guides);
            for (auto& guide : local->guides) transition(guide->GetImage());
        }
        if (local && local->lighting[0])
            for (auto& view : local->lighting) transition(view->GetImage());
        transition(output); transition(state.normalDepth->GetImage()); transition(state.albedoRoughness->GetImage());
        VkMemoryBarrier history{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        history.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        history.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        command.PipelineBarrier(compute | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, compute, {history}, {}, barriers);
        VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Path Tracing");
        if (sharedMode==VansPathGBuffer::Continue) state.sharedPrimary->Reset(command);
        if (sharedMode==VansPathGBuffer::Reuse)
        {
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "PT GBuffer Prepare");
            VkMemoryBarrier available{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            available.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            available.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,compute,{available});
        }
        if (rasterPrimary)
        {
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "PT Primary Visibility");
            VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            visible.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            visible.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(compute | VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,{visible});
            Require(state.primary->Record(command,state.layout,state.sets[slot],state.pendingViewProjection,
                params.camera,jitter->framebufferPixels,state.instanceData.data()),"PT primary visibility draw failed");
        }
        const std::vector<VkDescriptorSetLayout> layouts{state.layout, state.scene->GetGlobalDescriptorSetLayout()};
        const std::vector<VkDescriptorSet> sets{state.sets[slot], state.scene->GetGlobalDescriptorSet()};
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        if (!state.powerReady[slot])
        {
            command.EnsureComputeShader(*state.lightPower, layouts);
            state.device->MarkGraphics(command.GetVKCommandBuffer(),"pt.power.begin");
            command.DispatchCompute(*state.lightPower, 1, 1, 1, sets);
            state.device->MarkGraphics(command.GetVKCommandBuffer(),"pt.power.end");
            command.PipelineBarrier(compute, compute, {ready});
            state.powerReady[slot] = true;
        }
        if (local && skyStart>params.sampling.w)
        {
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "ReGIR");
            const glm::uvec4 build{params.sampling.w,skyStart-params.sampling.w,local->grid.slots,
                params.sampling.z+params.sequence.x+params.sequence.y*747796405u};
            command.EnsureComputeShader(*local->build,layouts);
            state.device->MarkGraphics(command.GetVKCommandBuffer(),"pt.regir.begin");
            command.DispatchCompute(*local->build,(build.z+63u)/64u,1,1,sets,&build,sizeof(build));
            state.device->MarkGraphics(command.GetVKCommandBuffer(),"pt.regir.end");
            command.PipelineBarrier(compute,compute,{ready});
        }
        command.EnsureComputeShader(integrator, layouts);
        const auto x = (state.extent.width+7u)/8u, y = (state.extent.height+7u)/8u;
        if (!local) command.DispatchCompute(*state.shader,x,y,1,sets);
        else
        {
            // Reuse the same two banks for every SPP. Only the final temporal reservoir
            // survives the frame. Spatial neighbors must never see a partially written bank.
            ready.dstAccessMask |= VK_ACCESS_SHADER_WRITE_BIT;
            if (nrc)
            {
                VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "NRC Update");
                nrc->Begin(command.GetVKCommandBuffer(),local->frames[slot].neural.GetMappedPtr());
                glm::uvec2 update{0,3};
                command.DispatchCompute(*state.shader,(nrc->training.width+7)/8,(nrc->training.height+7)/8,1,sets,&update,sizeof(update));
                command.PipelineBarrier(compute,compute,{ready});
            }
            if (auto* cache = state.sharc.get())
            {
                const auto resolve = [&](bool clear) {
                    glm::uvec2 step{params.sequence.x,unsigned(clear)};
                    command.EnsureComputeShader(*cache->resolve,layouts);
                    command.DispatchCompute(*cache->resolve,cache->entries/256,1,1,sets,&step,sizeof(step));
                    command.PipelineBarrier(compute,compute,{ready});
                };
                // Skinning can change every frame. Do not discard the static grid for
                // those updates alone. Keep full invalidation for light, rigid and terrain edits.
                if (resetHistory || resetDenoiser || transformsChanged || terrainChanged) resolve(true);
                {
                    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"SHaRC Update");
                    unsigned size = state.config.realtime.sharcDownscale*8;
                    glm::uvec2 step{0,0};
                    command.EnsureComputeShader(*cache->update,layouts);
                    command.DispatchCompute(*cache->update,(state.extent.width+size-1)/size,
                        (state.extent.height+size-1)/size,1,sets,&step,sizeof(step));
                    command.PipelineBarrier(compute,compute,{ready});
                }
                {
                    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"SHaRC Resolve");
                    resolve(false);
                }
                command.EnsureComputeShader(*state.shader,layouts);
            }
            if (cameraVolume)
            {
                VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"PT Camera Volume");
                const auto tile = local->volumeTile;
                const unsigned cols=(state.extent.width+tile-1)/tile, rows=(state.extent.height+tile-1)/tile;
                if (reuseFront)
                {
                    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"PT Front Visibility");
                    glm::uvec2 step{local->previous,PT_VOLUME_CLEAR_PASS};
                    // 左上角坐标允许为 -1，清零时覆盖额外的一行和一列。
                    command.DispatchCompute(*local->volumeShader,(cols+8)/8,(rows+8)/8,1,sets,&step,sizeof(step));
                    command.PipelineBarrier(compute,compute,{ready});
                    step.y=PT_VOLUME_FRONT_PASS;
                    command.DispatchCompute(*local->volumeShader,x,y,1,sets,&step,sizeof(step));
                    command.PipelineBarrier(compute,compute,{ready});
                    step.y=PT_VOLUME_BOUNDS_PASS;
                    command.DispatchCompute(*local->volumeShader,(cols+7)/8,(rows+7)/8,1,sets,&step,sizeof(step));
                    command.PipelineBarrier(compute,compute,{ready});
                }
                {
                    const glm::uvec2 step{local->previous,PT_VOLUME_LIGHT_PASS};
                    command.DispatchCompute(*local->volumeShader,(cols+7)/8,(rows+7)/8,64,sets,&step,sizeof(step));
                }
                command.PipelineBarrier(compute,compute,{ready});
                {
                    const glm::uvec2 step{local->previous,PT_VOLUME_SCAN_PASS};
                    command.DispatchCompute(*local->volumeShader,cols,rows,1,sets,&step,sizeof(step));
                }
                command.PipelineBarrier(compute,compute,{ready});
            }
            for (unsigned s=0;s<samples;++s)
            {
                if (s) command.PipelineBarrier(compute,compute,{ready});
                glm::uvec2 step{s,0};
                {
                    VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "PT Integrate");
                    // Four adjacent invocations share a camera pixel only for the
                    // existing single-sample RELAX continuation batches.
                    const bool cooperative = !state.sharc && !nrc && !state.config.realtime.UsesReplay() &&
                        relax && jitter && !reconstruction && samples==1 && params.path.x>1 &&
                        sharedMode!=VansPathGBuffer::Continue;
                    if (cooperative) step.y = PT_BRANCH_PASS;
                    constexpr unsigned pixelsPerGroup = 8/PT_BRANCH_WIDTH;
                    const auto groups = cooperative ? (state.extent.width+pixelsPerGroup-1)/pixelsPerGroup : x;
                    command.DispatchCompute(integrator,groups,y,1,sets,&step,sizeof(step));
                }
                if (sharedMode==VansPathGBuffer::Continue)
                {
                    auto consume = ready;
                    consume.srcAccessMask |= VK_ACCESS_TRANSFER_WRITE_BIT;
                    consume.dstAccessMask |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                    command.PipelineBarrier(compute | VK_PIPELINE_STAGE_TRANSFER_BIT,
                        compute | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,{consume});
                    {
                        VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "PT Continue Rays");
                        command.EnsureComputeShader(*shared->resume,layouts);
                        step.y = PT_RESUME_PASS;
                        command.DispatchComputeIndirect(*shared->resume,shared->queue.GetNativeBuffer(),4,sets,&step,sizeof(step));
                    }
                }
                command.PipelineBarrier(compute,compute,{ready});
                VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "PT DI Resolve");
                step.y = 1;
                auto& direct = continuation ? *continuation->resolve : integrator;
                if (continuation) command.EnsureComputeShader(direct,layouts);
                command.DispatchCompute(direct,x,y,1,sets,&step,sizeof(step));
            }
            if (nrc)
            {
                VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "NRC Query Train Resolve");
                command.PipelineBarrier(compute,compute,{ready});
                nrc->QueryAndTrain(command.GetVKCommandBuffer());
                command.PipelineBarrier(compute,compute,{ready});
                glm::uvec2 resolve{0,4};
                command.DispatchCompute(*state.shader,x,y,1,sets,&resolve,sizeof(resolve));
            }
            if (relax)
            {
                VANS_GPU_SCOPE(command.GetVKCommandBuffer(),
                    resetHistory || !state.historyValid ? "NRD RELAX Reset" :
                    !sameLights ? "NRD RELAX Light Change" :
                    materialsChanged ? "NRD RELAX Material Change" :
                    resetDenoiser ? "NRD RELAX Scene Change" : "NRD RELAX");
                relax->Record(command,slot,camera,resetHistory || resetDenoiser);
                glm::uvec2 composite{0,2};
                auto& compositeShader = continuation ? *continuation->resolve : *state.shader;
                command.DispatchCompute(compositeShader,x,y,1,sets,&composite,sizeof(composite));
            }
        }
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, output, compute,
            compute | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (reconstruction)
            for (auto& guide : local->guides)
                VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,guide->GetImage(),compute,
                    compute,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
                    VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        state.recordedSlot = slot;
        state.recorded = true;
        error.clear(); return true;
    }
    catch (const std::exception& failure) { state.DiscardProjection(); error = failure.what(); return false; }
}

// Camera-only effects use the current opaque depth after resolve. Keep the
// path sum, RELAX history, and the ray-visible transparent materials untouched.
void VansPathTracer::RecordParticles(VansVKCommandBuffer& command)
{
    auto& state = *m_State;
    const auto& particles = state.scene->GetPreparedParticles();
    auto& device = *state.device;
    auto drawState = device.GetGlobalRenderStateData();
    const auto surface = [&](const std::string& name) {
        auto& program = state.particlePrograms[name];
        if (!program)
        {
            auto& shaders = VansShaderManager::Get();
            auto entry = shaders.FindShaderEntry(name);
            Require(entry,"Missing particle surface shader");
            auto variant = *entry;
            variant.name = "PathTracing/"+name;
            program = shaders.LoadBuiltInGraphicsInstance(std::move(variant),device.GetLogicDevice());
        }
        Require(program != nullptr,"Missing path tracing surface shader");
        return program.get();
    };
    if (device.GetCurrentRenderSceneSnapshot().features.hasRainPrecipitation)
    {
        auto* rain = state.scene->GetRainRenderSystem();
        Require(rain && rain->Render(command,drawState,surface("RainStreak"),surface("RainSplash")),
            "Path tracing precipitation draw failed");
    }
    const auto& view = device.GetCurrentRenderViewSnapshot().view;
    std::vector<std::pair<float,const VansParticleDrawItem*>> sorted;
    sorted.reserve(particles.DrawItems().size());
    for (const auto& item : particles.DrawItems())
        sorted.emplace_back((view*glm::vec4(item.center,1)).z,&item);
    std::stable_sort(sorted.begin(),sorted.end(),[](const auto& a,const auto& b){return a.first<b.first;});
    for (const auto& [depth,item] : sorted)
    {
        auto* program=item->material->UsesProjectMaterial() ? item->material->ProjectPathTracingShader(*surface("Particle")) :
            surface(item->material->ForwardProgram());
        Require(program!=nullptr,"Particle project material lacks an independent PT shader");
        Require(item->material->Draw(command,drawState,particles.UploadBuffer(),*item,program),
            "Path tracing particle draw failed");
    }
}

void VansPathTracer::ResolveRecordedFrame(bool submitted, bool executed, bool graphicsQueued)
{
    auto& state = *m_State;
    if (!state.recorded) return;
    if (auto* local = state.localSampling.get()) local->guideLayouts.Resolve(local->guides, graphicsQueued);
    state.grassBuild.Resolve(state.recordedSlot, submitted, executed);
    if (state.localSampling && state.localSampling->nrc) state.localSampling->nrc->End(state.device->GetGraphicsQueue(),submitted && executed);
    if (state.localSampling && state.localSampling->relax) state.localSampling->relax->Resolve(submitted && executed);
    if (submitted && executed)
    {
        state.projection.Accept(state.recordedSlot);
        for (auto& mesh : state.deformed) mesh.frames[state.recordedSlot].submitted = mesh.revision;
        state.terrainBuilt = state.terrain != nullptr;
        state.acceptedPoses = std::move(state.pendingPoses);
        state.stats.accumulatedSamples = state.pendingSamples;
        state.stats.lastFrameSpp = state.pendingFrameSpp;
        state.sampleSequence = state.pendingSequence + state.pendingFrameSpp;
        std::swap(state.acceptedLights,state.pendingLights);
        state.acceptedFog = std::move(state.pendingFog);
        if (auto* local = state.localSampling.get())
        {
            local->previous ^= 1;
            local->acceptedCamera = local->pendingCamera;
        }
        state.acceptedTextureRevision = state.replicas[state.recordedSlot]->Revision();
        state.acceptedContentRevision = state.replicas[state.recordedSlot]->ContentRevision();
        state.acceptedViewProjection = state.pendingViewProjection;
        state.acceptedMaterials = std::move(state.pendingMaterials);
        state.acceptedCustom = std::move(state.pendingCustom);
        state.acceptedClothRevision = state.pendingClothRevision;
        state.acceptedLeaves = std::move(state.pendingLeaves);
        state.acceptedSkin = std::move(state.pendingSkin);
        state.acceptedHair = std::move(state.pendingHair);
        state.acceptedTransforms = std::move(state.pendingTransforms);
        state.acceptedSceneEpoch = state.pendingSceneEpoch; state.acceptedSky = state.pendingSky;
        state.acceptedSkyScale = state.pendingSkyScale;
        state.historyValid = true;
    }
    else state.DiscardProjection();
    state.recorded = false;
}
VansPathTracingSamplingStatus VansPathTracer::Statistics() const
{
    return m_State->historyValid ? m_State->stats : VansPathTracingSamplingStatus{};
}
VansPathTracer::ReconstructionGuides VansPathTracer::GetReconstructionGuides() const
{
    const auto& g = m_State->localSampling->guides;
    return {g[0]->GetImage(),g[1]->GetImage(),g[2]->GetImage(),g[3]->GetImage()};
}

VansPathTracer::DiagnosticViews VansPathTracer::GetDiagnosticViews() const
{
    const auto& state = *m_State;
    Require(state.historyValid && state.stats.accumulatedSamples, "No accepted path tracing samples are available");
    const auto* local = state.localSampling.get();
    DiagnosticViews views{state.accumulation, state.normalDepth->GetImage(), state.albedoRoughness->GetImage(),
        local ? &local->history[local->previous] : nullptr};
    if (state.sharc)
    {
        views.sharcCounters = &state.sharc->buffers[3];
        for (const auto& b : state.sharc->buffers) views.sharcBytes += b.GetAllocationSize();
        for (unsigned i=0;i<state.sets.size();++i) views.sharcBytes += local->frames[i].neural.GetAllocationSize();
    }
    if (local && state.config.realtime.UsesReplay()) views.indirectHistory = &local->replay[local->previous];
    if (local && local->relax)
    {
        views.motion = &local->relax->Signal(4);
        if (state.acceptedFog && !state.acceptedFog->volumes.empty()) views.cameraFog = &local->relax->Signal(7);
        for (unsigned i=0;i<2;++i)
        {
            views.split[i] = &local->relax->Signal(i);
            views.split[i+2] = &local->relax->Signal(i+5);
        }
    }
    if (local && local->exportLighting)
    {
        views.direct = &local->lighting[0]->GetImage();
        views.indirect = &local->lighting[1]->GetImage();
    }
    return views;
}
void VansPathTracer::AppendFrameResources(VansFrameSubmitNode& node, std::uint32_t slot) const
{
    const auto& state = *m_State;
    const auto& particles = state.scene->GetPreparedParticles();
    if (!particles.DrawItems().empty())
        node.resources.push_back({"TransparencyParticleUpload",VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT,VK_IMAGE_LAYOUT_UNDEFINED,
            false,false,false,false,VansPhysicalResourceIdentity::ForBuffer(particles.UploadBuffer())});
    const auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const auto buffer = [&](std::string name, const VansVKBuffer& resource, VkPipelineStageFlags stages, VkAccessFlags access, bool write) {
        node.resources.push_back({std::move(name), stages, access, VK_IMAGE_LAYOUT_UNDEFINED, false, write, true, false,
            VansPhysicalResourceIdentity::ForBuffer(resource.GetNativeBuffer())});
    };
    buffer("PathTracingAccumulation", state.accumulation, compute, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, true);
    if (state.sharedPrimary && state.sharedPrimary->mode==VansPathGBuffer::Continue)
        buffer("PathTracingRayQueue",state.sharedPrimary->queue,
            compute | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,true);
    const VkPipelineStageFlags geometryStages = state.primary ? compute | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : compute;
    if (state.primary)
    {
        buffer("PathTracingVisibilityLayers",state.primary->layers,
            compute | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,true);
        node.resources.push_back({"PathTracingVisibility",compute | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true,true,true,false,VansPhysicalResourceIdentity::ForImage(state.primary->visibility.GetImage())});
        node.resources.push_back({"PathTracingVisibilityDepth",VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,true,true,true,false,
            VansPhysicalResourceIdentity::ForImage(state.primary->depth.GetImage())});
    }
    buffer("PathTracingInstances", state.instances[slot], geometryStages, VK_ACCESS_SHADER_READ_BIT, false);
    if (!state.decalPages.empty()) buffer("PathTracingDecals", state.decalBuffers[slot], compute, VK_ACCESS_SHADER_READ_BIT, false);
    buffer("PathTracingMeshLayouts", state.meshLayouts, geometryStages, VK_ACCESS_SHADER_READ_BIT, false);
    buffer("PathTracingEmitters", state.emitters, compute, VK_ACCESS_SHADER_READ_BIT, false);
    buffer("PathTracingLights", state.lights[slot], compute, VK_ACCESS_SHADER_READ_BIT, false);
    // Video uploads already declare the entire image when a video layer is present.
    if (auto* array = state.scene->GetRectLightRenderResources().EmissiveArray();
        array && state.device->GetCurrentRenderSceneSnapshot().rectLightVideos.empty())
        node.resources.push_back({"RectLightVideoArray",compute,VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true,false,true,false,VansPhysicalResourceIdentity::ForImage(array->GetImage().GetImage())});
    auto& profiles = *state.scene->GetIESProfileManager();
    if (profiles.GetProfileCount())
        node.resources.push_back({"PathTracingIES",compute,VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true,false,true,false,VansPhysicalResourceIdentity::ForImage(profiles.GetIESProfileTexture().GetImage())});
    if (state.pendingLights.cookieRevision != Vans::VANS_FNV1A64_OFFSET_BASIS)
        buffer("LightCookieData",state.device->GetLightCookieDataBuffer(slot),compute,VK_ACCESS_SHADER_READ_BIT,false);
    buffer("PathTracingLightCDF", state.lightCdf[slot], compute, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, true);
    if (state.localSampling)
    {
        const auto& frame = state.localSampling->frames[slot];
        buffer("ReGIRGrid",frame.parameters,compute,VK_ACCESS_SHADER_READ_BIT,false);
        buffer("ReGIRLightVolumes",frame.volumes,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true);
        buffer("ReGIRProposals",frame.proposals,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true);
        const auto& di = *state.localSampling;
        buffer("PathTracingDIFrame",frame.reuse,compute,VK_ACCESS_SHADER_READ_BIT,false);
        if (di.volumeTile)
            buffer("PathTracingCameraVolume",di.cameraVolume,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true);
        buffer("PathTracingDIPrevious",di.history[di.previous],compute,VK_ACCESS_SHADER_READ_BIT,false);
        buffer("PathTracingDICurrent",di.history[1-di.previous],compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true);
        if (di.nrc)
        {
            buffer("PathTracingNRCFrame",frame.neural,compute,VK_ACCESS_UNIFORM_READ_BIT,false);
            buffer("PathTracingNRCLobes",di.lobeShare,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true);
        }
        else if (state.sharc)
        {
            buffer("SHaRCFrame",frame.neural,compute,VK_ACCESS_UNIFORM_READ_BIT,false);
            for (unsigned i=0;i<4;++i)
                buffer("SHaRC/"+std::to_string(i),state.sharc->buffers[i],compute,
                    VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true);
        }
        else if (state.config.realtime.UsesReplay())
        {
            buffer("PathTracingReplayPrevious",di.replay[di.previous],compute,VK_ACCESS_SHADER_READ_BIT,false);
            buffer("PathTracingReplayCurrent",di.replay[1-di.previous],compute,VK_ACCESS_SHADER_WRITE_BIT,true);
        }
        if (state.config.RequestsRR())
            for (unsigned i=0;i<di.guides.size();++i)
                node.resources.push_back({"PathTracingGuide/"+std::to_string(i),compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,true,true,true,false,VansPhysicalResourceIdentity::ForImage(di.guides[i]->GetImage().GetImage())});
        if (di.lighting[0])
            for (unsigned i=0;i<di.lighting.size();++i)
                node.resources.push_back({"PathTracingLighting/"+std::to_string(i),compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                    VK_IMAGE_LAYOUT_GENERAL,true,true,true,false,VansPhysicalResourceIdentity::ForImage(di.lighting[i]->GetImage().GetImage())});
        if (di.relax)
            for (unsigned i=0;i<PTDenoiser::Signals;++i)
                node.resources.push_back({"PathTracingRelax/"+std::to_string(i),compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                    VK_IMAGE_LAYOUT_GENERAL,true,true,true,false,VansPhysicalResourceIdentity::ForImage(di.relax->Signal(i).GetImage())});
    }
    buffer("PathTracingParameters", state.parameters[slot], compute, VK_ACCESS_UNIFORM_READ_BIT, false);
    if (!state.terrain) buffer("PathTracingNeutralInteraction", state.neutralInteraction[slot], compute, VK_ACCESS_UNIFORM_READ_BIT, false);
    const auto& geometry = state.scene->GetRayTracingGeometry();
    const auto& top = state.projection.transformRevision ? state.moving[slot] : geometry.slots[slot];
    const bool build = state.projection.NeedsBuild(slot);
    const auto asStage = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    const auto read = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    const auto write = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    buffer("PathTracingAS", top.storage, build ? compute | asStage : compute, build ? read | write : read, build);
    if (state.terrain)
    {
        const bool update = !state.terrainBuilt;
        buffer("PathTracingTerrainHeights",state.terrainHeights,compute,
            VK_ACCESS_SHADER_READ_BIT | (update ? VK_ACCESS_SHADER_WRITE_BIT : 0u),update);
        state.projection.AppendBlas(node,"PathTracingTerrainAS",state.terrainBlas.storage.GetNativeBuffer(),slot,update);
        if (update)
        {
            buffer("PathTracingTerrainBoxes",state.terrainBoxes,geometryStages | asStage,
                VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,true);
            buffer("PathTracingTerrainScratch",state.terrainBlas.scratch,asStage,read | write,true);
        }
        else if (state.primary) buffer("PathTracingTerrainBoxes",state.terrainBoxes,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT,false);
    }
    if (build)
    {
        buffer("PathTracingASInstances", top.instances, asStage, VK_ACCESS_SHADER_READ_BIT, false);
        buffer("PathTracingASScratch", top.scratch, asStage, read | write, true);
    }
    auto grass = state.grassBatches.begin();
    auto stream = state.deformed.begin();
    for (std::size_t i = 0; i < state.indexBindings.size(); ++i)
    {
        if (grass != state.grassBatches.end() && grass->meshIndex == i)
        {
            const auto suffix = "/" + std::to_string(i);
            const bool init = !state.grassBuild.Ready();
            const auto inputStages = geometryStages | (init ? asStage : 0u);
            const auto inputAccess = VK_ACCESS_SHADER_READ_BIT | (init ? VK_ACCESS_SHADER_WRITE_BIT : 0u);
            buffer("PathTracingVertices" + suffix, grass->vertices, inputStages, inputAccess, init);
            buffer("PathTracingIndices" + suffix, grass->indices, inputStages, inputAccess, init);
            state.projection.AppendBlas(node,"PathTracingGrassAS" + suffix,grass->blas.storage.GetNativeBuffer(),slot,init);
            if (init)
            {
                const auto view = grass->system.GetGrassView();
                const auto source = state.SourceBuffers(*grass->part.mesh);
                buffer("PathTracingGrassScratch" + suffix, grass->blas.scratch, asStage, read | write, true);
                buffer("PathTracingGrassSource" + suffix, source.vertices, compute, VK_ACCESS_SHADER_READ_BIT, false);
                buffer("PathTracingGrassElements" + suffix, source.indices, compute, VK_ACCESS_SHADER_READ_BIT, false);
                buffer("PathTracingGrassIDs" + suffix, grass->remap, compute, VK_ACCESS_SHADER_READ_BIT, false);
                buffer("PathTracingGrassScatter" + suffix, view.scatter, compute, VK_ACCESS_UNIFORM_READ_BIT, false);
                buffer("PathTracingGrassInstances" + suffix, view.instances, compute, VK_ACCESS_SHADER_READ_BIT, false);
            }
            ++grass;
            continue;
        }
        const bool dynamicMesh = stream != state.deformed.end() && stream->meshIndex == i;
        const bool deform = dynamicMesh && stream->revision != stream->frames[slot].submitted;
        VansPathFrameGeometry::AppendIndices(node,i,state.indexBindings[i].buffer,geometryStages,deform);
        if (dynamicMesh)
        {
            const auto& frame = stream->frames[slot];
            const auto add = [&](const char* key, const VansVKBuffer& resource, VkPipelineStageFlags stages,
                VkAccessFlags access, bool written) {
                buffer(std::string(key) + "/" + std::to_string(i), resource, stages, access, written);
            };
            state.projection.AppendBlas(node,"PathTracingDynamicAS/" + std::to_string(i),frame.blas.storage.GetNativeBuffer(),slot,deform);
            if (deform)
            {
                add("PathTracingDynamicScratch", frame.blas.scratch, asStage, read | write, true);
                if (stream->cloth)
                    add("PathTracingClothSource", *stream->source, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, false);
                else
                {
                    add("PathTracingSkinSource", state.SourceBuffers(*stream->mesh).vertices, compute, VK_ACCESS_SHADER_READ_BIT, false);
                    add("PathTracingSkinIDs", *stream->binding.boneIDBuffer, compute, VK_ACCESS_SHADER_READ_BIT, false);
                    add("PathTracingSkinWeights", *stream->binding.boneWeightBuffer, compute, VK_ACCESS_SHADER_READ_BIT, false);
                    add("PathTracingSkinPose", stream->binding.gpuBinding->GetCurrentPoseBuffer(slot), compute, VK_ACCESS_SHADER_READ_BIT, false);
                }
            }
            const auto stage = stream->cloth ? VK_PIPELINE_STAGE_TRANSFER_BIT : compute;
            const auto access = stream->cloth ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT;
            if (state.instanceData[stream->instance].toPrevious[3][3] < 0.f)
                add("PathTracingPreviousVertices", stream->frames[stream->vertexBank ^ 1u].vertices, compute, VK_ACCESS_SHADER_READ_BIT, false);
            add("PathTracingVertices", stream->frames[stream->vertexBank].vertices, deform ? geometryStages | asStage | stage : geometryStages,
                VK_ACCESS_SHADER_READ_BIT | (deform ? access : 0u), deform);
            ++stream;
            continue;
        }
        node.resources.push_back({"PathTracingVertices/" + std::to_string(i), geometryStages, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            false, false, true, false, VansPhysicalResourceIdentity::ForBuffer(state.vertexBindings[i].buffer)});
    }
    const char* guideNames[]{"PathTracingNormalDepth", "PathTracingAlbedoRoughness"};
    std::size_t guideIndex = 0;
    for (auto* guide : {state.normalDepth.get(), state.albedoRoughness.get()})
        node.resources.push_back({guideNames[guideIndex++], compute, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
            true, true, true, false, VansPhysicalResourceIdentity::ForImage(guide->GetImage().GetImage())});
    node.resources.push_back({"SkyRadiance", compute, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        true, false, true, false, VansPhysicalResourceIdentity::ForImage(state.scene->GetSkyLighting().Radiance()->GetImage().GetImage())});
}
}
