#include "VansSceneProjectResourceBuilder.h"
#include "../VansGBufferLayout.h"

#include "../VansGraphicsDevice.h"
#include "../VansShaderManager.h"
#include "../TextureStreaming/VansTextureStreaming.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKMemoryAllocator.h"
#include "../../Util/VansLog.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../MaterialCore/VansDefaultMaterialTexture.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../../SceneCore/VansSceneRenderNodeConfig.h"
#include "../../SceneCore/VansSceneRuntimeProjection.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <variant>
#include <vector>

namespace VansGraphics
{
namespace
{
TexturePrecision ParseTexturePrecision(const std::string& value, TexturePrecision fallback)
{
    if (value == "low8" || value == "8" || value == "rgba8") return LOW_PRES_8;
    if (value == "mid16" || value == "16" || value == "rgba16") return MID_PRES_16;
    if (value == "high32" || value == "32" || value == "rgba32") return HIGH_PRES_32;
    if (value == "hdr16" || value == "float16" || value == "rgba16f") return HDR_PRES_16;
    return fallback;
}

VkSamplerAddressMode ParseSamplerAddressMode(const std::string& value, VkSamplerAddressMode fallback)
{
    if (value == "repeat") return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if (value == "mirroredRepeat" || value == "mirror") return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    if (value == "clampToEdge" || value == "clamp") return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (value == "clampToBorder" || value == "border") return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    return fallback;
}

VansTexture::TextureLoadDesc BuildTextureLoadDesc(
    const std::string& path,
    bool isSRGB,
    bool useCompress = true,
    bool needMip = true,
    const std::string& precision = "low8",
    int importChannel = 4,
    const std::string& addressMode = "repeat",
    const std::string& cookedPath = {},
	bool retainRgba8Pixels = false,
	std::uint32_t maxResidentDimension = 0)
{
    VansTexture::TextureLoadDesc desc{};
    desc.path = path;
    desc.cookedPath = cookedPath;
    desc.isSRGB = isSRGB;
    desc.useCompress = useCompress;
    desc.needMip = needMip;
    desc.precision = ParseTexturePrecision(precision, LOW_PRES_8);
    desc.importChannel = importChannel;
    desc.addressMode = ParseSamplerAddressMode(addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT);
	desc.retainRgba8Pixels = retainRgba8Pixels;
	desc.maxResidentDimension = maxResidentDimension;
    return desc;
}

Vans::VansAssetDatabase* FindAuthoringDatabase(Vans::VansAssetGuid guid)
{
    Vans::VansProjectManager& projectManager = Vans::VansProjectManager::Get();
    if (Vans::VansAssetDatabase* projectDatabase = projectManager.GetAssetDatabase())
    {
        if (projectDatabase->Find(guid))
            return projectDatabase;
    }
    if (Vans::VansAssetDatabase* builtInDatabase = projectManager.GetBuiltInAssetDatabase())
    {
        if (builtInDatabase->Find(guid))
            return builtInDatabase;
    }
    return nullptr;
}

std::optional<Vans::VansTextureArtifactEnsureResult> EnsureEditorTextureArtifact(
    const std::string& assetGuid)
{
    Vans::VansAssetGuid guid;
    if (!Vans::VansAssetGuid::TryParse(assetGuid, guid))
        return std::nullopt;
    Vans::VansAssetDatabase* database = FindAuthoringDatabase(guid);
    if (!database)
        return std::nullopt;
    return database->EnsureTextureArtifact(guid);
}

void LoadTexture2DFromDesc(VansTexture& texture, VansVKDevice& device, const VansTexture::TextureLoadDesc& desc)
{
    texture.LoadTexture(device.GetCommandBuffer(), desc);
}

std::filesystem::path ResolvePathUnderPrefix(const std::string& pathPrefix, const std::string& path)
{
    std::filesystem::path fsPath(path);
    if (fsPath.is_absolute())
        return fsPath;
    return std::filesystem::path(pathPrefix) / fsPath;
}

VkShaderStageFlagBits ParseShaderStageName(const std::string& stageName)
{
    static const std::unordered_map<std::string, VkShaderStageFlagBits> stages = {
        { "vertex", VK_SHADER_STAGE_VERTEX_BIT },
        { "vert", VK_SHADER_STAGE_VERTEX_BIT },
        { "fragment", VK_SHADER_STAGE_FRAGMENT_BIT },
        { "frag", VK_SHADER_STAGE_FRAGMENT_BIT },
        { "compute", VK_SHADER_STAGE_COMPUTE_BIT },
        { "comp", VK_SHADER_STAGE_COMPUTE_BIT },
        { "geometry", VK_SHADER_STAGE_GEOMETRY_BIT },
        { "geom", VK_SHADER_STAGE_GEOMETRY_BIT },
        { "tessControl", VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT },
        { "tesc", VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT },
        { "tessEval", VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT },
        { "tese", VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT },
        { "rayGen", VK_SHADER_STAGE_RAYGEN_BIT_KHR },
        { "rgen", VK_SHADER_STAGE_RAYGEN_BIT_KHR },
        { "miss", VK_SHADER_STAGE_MISS_BIT_KHR },
        { "rmiss", VK_SHADER_STAGE_MISS_BIT_KHR },
        { "closestHit", VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR },
        { "rchit", VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR },
        { "anyHit", VK_SHADER_STAGE_ANY_HIT_BIT_KHR },
        { "rahit", VK_SHADER_STAGE_ANY_HIT_BIT_KHR },
        { "intersection", VK_SHADER_STAGE_INTERSECTION_BIT_KHR },
        { "rint", VK_SHADER_STAGE_INTERSECTION_BIT_KHR },
    };
    auto it = stages.find(stageName);
    return it != stages.end() ? it->second : static_cast<VkShaderStageFlagBits>(0);
}

VkCompareOp ParseCompareOp(const std::string& value, VkCompareOp fallback)
{
    static const std::unordered_map<std::string, VkCompareOp> ops = {
        { "never", VK_COMPARE_OP_NEVER },
        { "less", VK_COMPARE_OP_LESS },
        { "equal", VK_COMPARE_OP_EQUAL },
        { "lessOrEqual", VK_COMPARE_OP_LESS_OR_EQUAL },
        { "greater", VK_COMPARE_OP_GREATER },
        { "notEqual", VK_COMPARE_OP_NOT_EQUAL },
        { "greaterOrEqual", VK_COMPARE_OP_GREATER_OR_EQUAL },
        { "always", VK_COMPARE_OP_ALWAYS },
    };
    auto it = ops.find(value);
    return it != ops.end() ? it->second : fallback;
}

VkCullModeFlags ParseCullMode(const std::string& value, VkCullModeFlags fallback)
{
    if (value == "none") return VK_CULL_MODE_NONE;
    if (value == "front") return VK_CULL_MODE_FRONT_BIT;
    if (value == "back") return VK_CULL_MODE_BACK_BIT;
    if (value == "frontAndBack") return VK_CULL_MODE_FRONT_AND_BACK;
    return fallback;
}

VkPolygonMode ParsePolygonMode(const std::string& value, VkPolygonMode fallback)
{
    if (value == "fill") return VK_POLYGON_MODE_FILL;
    if (value == "line" || value == "wireframe") return VK_POLYGON_MODE_LINE;
    if (value == "point") return VK_POLYGON_MODE_POINT;
    return fallback;
}

VkFrontFace ParseFrontFace(const std::string& value, VkFrontFace fallback)
{
    if (value == "clockwise" || value == "cw") return VK_FRONT_FACE_CLOCKWISE;
    if (value == "counterClockwise" || value == "ccw") return VK_FRONT_FACE_COUNTER_CLOCKWISE;
    return fallback;
}

VkPrimitiveTopology ParsePrimitiveTopology(const std::string& value, VkPrimitiveTopology fallback)
{
    static const std::unordered_map<std::string, VkPrimitiveTopology> topologies = {
        { "pointList", VK_PRIMITIVE_TOPOLOGY_POINT_LIST },
        { "lineList", VK_PRIMITIVE_TOPOLOGY_LINE_LIST },
        { "lineStrip", VK_PRIMITIVE_TOPOLOGY_LINE_STRIP },
        { "triangleList", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST },
        { "triangleStrip", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP },
        { "triangleFan", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN },
        { "lineListWithAdjacency", VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY },
        { "lineStripWithAdjacency", VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY },
        { "triangleListWithAdjacency", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY },
        { "triangleStripWithAdjacency", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY },
        { "patchList", VK_PRIMITIVE_TOPOLOGY_PATCH_LIST },
    };
    auto it = topologies.find(value);
    return it != topologies.end() ? it->second : fallback;
}

}

}

namespace VansGraphics
{
bool VansSceneProjectResourceBuilder::LoadMeshes(VansScene& scene,
    const std::vector<Vans::VansSceneMeshResourceRequest>& meshes,
    const Vans::VansSceneResourceLoadContext& loadContext,
    VkDevice& device,
    VansVKDevice* vkDevice)
{
	bool success = true;
	std::size_t gpuMeshes = 0;
	std::size_t cpuOnlyMeshes = 0;
	for (const auto& sceneMesh : meshes)
	{
		const auto resolved = loadContext.ResolveMesh(sceneMesh);
		if ((resolved.cookedOnly && !resolved.artifactAvailable) ||
			(!resolved.artifactAvailable && !resolved.sourceAvailable))
		{
			VANS_LOG_ERROR("[SceneResource] Mesh '" << sceneMesh.name
				<< "' cannot be resolved from asset index. guid=" << sceneMesh.assetGuid
				<< " source=" << resolved.sourcePath.string()
				<< " artifact=" << resolved.artifactPath.string());
			success = false;
			continue;
		}
		const std::string meshPath = resolved.sourcePath.string();
		const std::string cachePath = resolved.artifactPath.string();
		const auto* cacheFile = &resolved.artifactFile;
		const auto* source = sceneMesh.sourceFingerprint ? &*sceneMesh.sourceFingerprint : nullptr;
		const bool importTangent = Vans::RequiresMeshTangentImport(sceneMesh);
		const bool rayTracing = sceneMesh.uploadGpu && sceneMesh.supportRayTracing;
		VkDevice meshDevice = sceneMesh.uploadGpu ? device : VK_NULL_HANDLE;
		VkQueue meshQueue = sceneMesh.uploadGpu ? vkDevice->GetGraphicsQueue() : VK_NULL_HANDLE;
		auto* commands = sceneMesh.uploadGpu ? &vkDevice->GetCommandBuffer() : nullptr;
		auto mesh = std::make_unique<VansMesh>(sceneMesh.needCpuData, rayTracing);
		if (sceneMesh.loadMultiMesh)
		{
			mesh->LoadMultiMesh(meshDevice, meshQueue, commands, meshPath, importTangent, rayTracing,
				sceneMesh.needCpuData, sceneMesh.scaleFactor, sceneMesh.skeletalImport,
				cachePath, resolved.cookedOnly, /*extractEmbeddedAnimationClips=*/sceneMesh.uploadGpu, cacheFile,
				source, /*triangleDataOnly=*/!sceneMesh.uploadGpu);
		}
		else
		{
			mesh->LoadMesh(meshDevice, meshQueue, commands, meshPath, importTangent,
				cachePath, resolved.cookedOnly, sceneMesh.scaleFactor, cacheFile,
				source, /*triangleDataOnly=*/!sceneMesh.uploadGpu);
		}
		const bool hasGeometry = sceneMesh.loadMultiMesh ? !mesh->m_SubMeshes.empty() :
			mesh->GetMeshVertexCount() > 0 && mesh->GetIndexCount() > 0;
		if (!hasGeometry || (sceneMesh.uploadGpu && !mesh->HasGpuGeometry()))
		{
			VANS_LOG_ERROR("[SceneResource] Mesh load produced no usable geometry: " << sceneMesh.assetGuid);
			success = false;
			continue;
		}
		if (sceneMesh.uploadGpu)
			++gpuMeshes;
		else
		{
			++cpuOnlyMeshes;
			mesh->DiscardRenderImportData();
		}
		mesh->SetName(sceneMesh.name);
		scene.AddMeshAsset(mesh.release());
	}
	if (!meshes.empty())
		VANS_LOG("[SceneResource] Mesh storage: GPU=" << gpuMeshes << " CPU-only=" << cpuOnlyMeshes);
	return success;
}

bool VansSceneProjectResourceBuilder::LoadShadersFromRegistry(VansScene& scene,
    const std::string& pathPrefix,
    VkDevice& device)
{
    auto& manager = VansGraphics::VansShaderManager::Get();

    // Load all registered shaders through the manager.
    // This correctly handles Graphics / Compute / RayTracing shader types
    // and populates the manager's internal records so that FindGraphicsShader /
    // FindComputeShader / FindRayTracingShader return valid pointers.
	const Vans::VansDerivedArtifactLocation shaderCache =
		Vans::VansDerivedArtifactLayout::EngineShaderCache(pathPrefix);
	const bool loaded = manager.LoadAll(pathPrefix, shaderCache.path, device);
	if (!loaded)
		return false;

    // Populate VansScene shader assets for backward compatibility with
    // scene shader lookups used by material-pass binding.
    scene.SyncShaderAssetsFromShaderManager();
	return true;
}

bool VansSceneProjectResourceBuilder::RegisterShaders(VansScene& scene,
    const std::vector<Vans::VansSceneShaderResourceRequest>& shaders,
    const Vans::VansSceneResourceLoadContext& loadContext,
    VkDevice& device,
    bool loadRegisteredShaders)
{
    auto& manager = VansGraphics::VansShaderManager::Get();
	bool valid = true;
	std::vector<VansShaderEntry> resolvedEntries;
	resolvedEntries.reserve(shaders.size());

    for (const Vans::VansSceneShaderResourceRequest& shaderRequest : shaders)
    {
        VansShaderEntry entry{};
        entry.name = shaderRequest.name;
        entry.assetGuid = shaderRequest.assetGuid;
        if (entry.name.empty())
        {
			VANS_LOG_ERROR("[VansScene] Shader asset is missing its required name");
			valid = false;
            continue;
        }

		const Vans::VansResolvedSceneResourcePath resolved = loadContext.ResolveShader(shaderRequest);
		if (!resolved.valid)
		{
			VANS_LOG_ERROR("[VansScene] Shader asset '" << entry.name
				<< "' cannot be resolved from asset index: " << resolved.error);
			valid = false;
			continue;
		}

		entry.relativePath = resolved.sourcePath.string();
		entry.artifactRoot = shaderRequest.artifactRoot;
        entry.kind = shaderRequest.kind == "compute"
            ? VansManagedShaderKind::Compute
            : (shaderRequest.kind == "rayTracing" || shaderRequest.kind == "raytracing"
                ? VansManagedShaderKind::RayTracing
                : VansManagedShaderKind::Graphics);
        entry.pushConstantSize = std::max(shaderRequest.pushConstantSize, 0);
        if (entry.kind == VansManagedShaderKind::Graphics && shaderRequest.pushConstantSize < 0)
            entry.pushConstantSize = 0;
        entry.depthTest = shaderRequest.depthTest ? VK_TRUE : VK_FALSE;
        entry.depthWrite = shaderRequest.depthWrite ? VK_TRUE : VK_FALSE;
        entry.depthCompareOp = ParseCompareOp(shaderRequest.depthCompare, VK_COMPARE_OP_LESS_OR_EQUAL);
        entry.cullMode = ParseCullMode(shaderRequest.cull, VK_CULL_MODE_BACK_BIT);
        entry.enableAlphaBlend = shaderRequest.alphaBlend;
        entry.enableDecalBlend = shaderRequest.decalBlend;
        entry.enableAdditiveBlend = shaderRequest.additiveBlend;
        entry.additiveBlendAttachmentMask = shaderRequest.additiveBlendAttachmentMask;
        entry.enablePremultipliedAlphaBlend = shaderRequest.premultipliedAlphaBlend;
        entry.colorAttachmentCount = shaderRequest.colorAttachmentCount;
        entry.colorAttachmentBlends = shaderRequest.colorAttachmentBlends;
        if (entry.colorAttachmentCount < 0 && shaderRequest.renderPath == "deferredSurface")
            entry.colorAttachmentCount = VansGBufferColorAttachmentCount;
        entry.polygonMode = ParsePolygonMode(shaderRequest.polygonMode, VK_POLYGON_MODE_FILL);
        entry.frontFace = ParseFrontFace(shaderRequest.frontFace, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        entry.primitiveTopology = ParsePrimitiveTopology(shaderRequest.primitiveTopology, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        entry.patchControlPoints = std::max(shaderRequest.patchControlPoints, 1u);
        entry.materialPasses = shaderRequest.materialPasses;

        for (const auto& [stageName, stageFile] : shaderRequest.stages)
        {
            VkShaderStageFlagBits stage = ParseShaderStageName(stageName);
            if (stage == 0)
            {
				VANS_LOG_ERROR("[VansScene] Shader '" << entry.name
                    << "' has unknown stage '" << stageName << "'");
				valid = false;
                continue;
            }
            entry.explicitStageFiles[stage] = stageFile;
        }

		resolvedEntries.push_back(std::move(entry));
    }
	if (!valid)
		return false;

	for (VansShaderEntry& entry : resolvedEntries)
		manager.RegisterShader(std::move(entry));

	const bool loaded = !loadRegisteredShaders || manager.LoadAll("", {}, device);
	if (!loaded)
		return false;
    scene.SyncShaderAssetsFromShaderManager();
	return true;
}

bool VansSceneProjectResourceBuilder::RegisterTextureStream(VansScene& scene, VansTexture& texture,
    const Vans::VansSceneTextureResourceRequest& request,
    const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device)
{
    using Fallback = Vans::VansTextureStreamFallback;
    const auto location = loadContext.LocateCookedTexture(request.assetGuid);
    if (!location || request.streamFallback == Fallback::None)
        return false;

    const char* name = request.streamFallback == Fallback::Normal ? "defaultNormal" :
        request.streamFallback == Fallback::Black ? "defaultMetal" : "defaultAlbedo";
    auto* fallback = static_cast<VansTexture*>(scene.GetTextureAsset(name));
    const auto address = ParseSamplerAddressMode(request.addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    return device.RegisterTextureStream(texture, fallback,
        { location->locator, location->artifactPath, request.maxResidentDimension },
        request.srgb, request.useCompress, request.importChannel, address);
}

void VansSceneProjectResourceBuilder::AdmitResidentTextureStreamsAtIdle(VansScene& scene,
    const std::vector<Vans::VansSceneTextureResourceRequest>& requests,
    const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device)
{
    for (const auto& request : requests)
    {
        if (request.streamFallback == Vans::VansTextureStreamFallback::None)
            continue;
        auto* texture = dynamic_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(request.assetGuid));
        if (texture && !VansVKDevice::GetTextureStreamHandle(*texture) &&
            !RegisterTextureStream(scene, *texture, request, loadContext, device))
        {
            VANS_LOG_WARN("[TextureStreaming] Keeping resident texture " << request.assetGuid
                << " because its cooked source or sampled image could not be registered");
        }
    }
}

bool VansSceneProjectResourceBuilder::MatchesTextureStreamSampler(const VansTexture& texture, const std::string& addressMode)
{
    return VansVKDevice::MatchesTextureStreamSampler(texture,
        ParseSamplerAddressMode(addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT));
}

bool VansSceneProjectResourceBuilder::ReplaceTextureStreamSource(VansScene& scene, VansTexture& texture,
    const Vans::VansSceneTextureResourceRequest& request,
    const Vans::VansSceneResourceLoadContext& loadContext, std::string& error)
{
    const auto location = loadContext.LocateCookedTexture(request.assetGuid);
    if (!location)
    {
        error = "Published cooked texture is unavailable";
        return false;
    }

    Vans::VansReadFileLease file;
    if (const auto ioError = Vans::VansOpenRead(location->locator, file))
    {
        error = "Cannot identify the published cooked texture: " + ioError.Message();
        return false;
    }

    class ReplaceSourceTransaction final : public IVansRenderThreadTransaction
    {
    public:
        ReplaceSourceTransaction(VansTextureStreamHandle handle, VansTextureStreamSource source,
            Vans::VansReadFileMetadata file, const Vans::VansSceneTextureResourceRequest& request)
            : m_Handle(handle), m_Source(std::move(source)), m_File(file), m_Srgb(request.srgb),
              m_Compressed(request.useCompress), m_Channels(request.importChannel),
              m_AddressMode(ParseSamplerAddressMode(request.addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT)) {}

        bool Execute(VansGraphicsDevice& backend) override
        {
            auto* device = dynamic_cast<VansVKDevice*>(&backend);
            return device && device->ReplaceTextureStreamSource(m_Handle, std::move(m_Source), m_File,
                m_Srgb, m_Compressed, m_Channels, m_AddressMode);
        }
        bool RequiresIdle() const override { return false; }

    private:
        VansTextureStreamHandle m_Handle;
        VansTextureStreamSource m_Source;
        Vans::VansReadFileMetadata m_File;
        bool m_Srgb;
        bool m_Compressed;
        int m_Channels;
        VkSamplerAddressMode m_AddressMode;
    };

    const VansTextureStreamSource source{ location->locator, location->artifactPath, request.maxResidentDimension };
    if (scene.ExecuteRenderThreadTransaction(std::make_unique<ReplaceSourceTransaction>(
        VansVKDevice::GetTextureStreamHandle(texture), source, file.Metadata(), request)))
        return true;
    error = "The active texture stream could not accept the source with its current sampler";
    return false;
}

struct VansPendingTextureResidency::Entry
{
    std::string guid, name;
    VansTextureStreamHandle original;
    VansTextureStreamSource source;
    Vans::VansReadFileMetadata file;
    bool srgb, compressed;
    int channels;
    VkSamplerAddressMode address;
    VansTextureResidencyTarget target;
    std::shared_ptr<const VansTextureResidencyTicket> ticket;

    bool QueueIfNeeded(VansVKDevice& device, const VansTexture* texture)
    {
        if (ticket || (texture &&
            device.CanKeepStreamedTexture(*texture, file, source.maxResidentDimension, srgb, compressed, channels, address)))
            return true;
        ticket = device.PrepareResidentTexture(texture, source, file, srgb, compressed, channels, address, target);
        return static_cast<bool>(ticket);
    }
};

VansPendingTextureResidency::VansPendingTextureResidency() = default;
VansPendingTextureResidency::~VansPendingTextureResidency() = default;

bool VansPendingTextureResidency::Begin(VansScene& scene,
    const std::vector<Vans::VansSceneTextureResourceRequest>& requests,
    const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device, std::string& error,
    const std::unordered_set<std::string>& coldTextures)
{
    for (const auto& request : requests)
    {
        const bool fixed = request.streamFallback == Vans::VansTextureStreamFallback::None;
        const bool requested = coldTextures.count(request.assetGuid) != 0;
        if (!fixed && !requested)
            continue;
        const auto* texture = dynamic_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(request.assetGuid));
        const auto handle = texture ? VansVKDevice::GetTextureStreamHandle(*texture) : 0;
        if (texture ? (!fixed || !handle) : !requested)
            continue;
        const auto address = ParseSamplerAddressMode(request.addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT);
        const auto location = loadContext.LocateCookedTexture(request.assetGuid);
        const bool cookedSampledTexture = location && request.textureType == TEXTURE_2D && request.needMip &&
            !request.retainRgba8Pixels && ParseTexturePrecision(request.precision, LOW_PRES_8) == LOW_PRES_8;
        // 无法用流送后端表示的冷资源由场景资源 owner 沿原有格式路径装配。
        if (!texture && !cookedSampledTexture)
            continue;
        Vans::VansReadFileLease file;
        if (!cookedSampledTexture || (texture && !VansVKDevice::MatchesTextureStreamSampler(*texture, address)) ||
            Vans::VansOpenRead(location->locator, file))
        {
            error = "Cannot prepare cooked sampled residency for texture " + request.assetGuid;
            return false;
        }
        auto& entry = m_Entries.emplace_back(Entry{request.assetGuid, request.name, handle,
            {location->locator, location->artifactPath, request.maxResidentDimension}, file.Metadata(),
            request.srgb, request.useCompress, request.importChannel, address,
            fixed ? VansTextureResidencyTarget::Fixed : VansTextureResidencyTarget::StreamTail, {}});
        if (!entry.QueueIfNeeded(device, texture))
        {
            error = "Could not queue resident candidate for texture " + entry.guid;
            return false;
        }
    }
    return true;
}

VansTextureResidencyStatus VansPendingTextureResidency::Status(std::string& error) const
{
    using Status = VansTextureResidencyStatus;
    auto batch = Status::Ready;
    for (const auto& entry : m_Entries)
    {
        const auto status = entry.ticket ? entry.ticket->Status() : Status::Ready;
        if (status == Status::Failed || status == Status::BudgetDenied)
        {
            error = (status == Status::BudgetDenied ? "GPU heap budget denied texture " :
                "Resident candidate failed for texture ") + entry.guid;
            return status;
        }
        if (status == Status::Preparing)
            batch = status;
    }
    return batch;
}

VansTextureResidencyStatus VansPendingTextureResidency::Revalidate(VansScene& scene, VansVKDevice& device, std::string& error)
{
    using Status = VansTextureResidencyStatus;
    for (auto& entry : m_Entries)
    {
        const auto* texture = dynamic_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(entry.guid));
        Vans::VansReadFileLease file;
        const bool targetUnchanged = entry.original ?
            texture && VansVKDevice::GetTextureStreamHandle(*texture) == entry.original :
            !texture && !scene.GetPlannedTextureAsset(entry.name);
        if (!targetUnchanged || Vans::VansOpenRead(entry.source.locator, file) ||
            !(file.Metadata() == entry.file) || !entry.QueueIfNeeded(device, texture))
        {
            error = "Resident texture changed during preparation: " + entry.guid;
            return Status::Failed;
        }
    }
    return this->Status(error);
}

std::unique_ptr<VansTexture> VansPendingTextureResidency::TakeColdTextureAtIdle(
    const std::string& guid, VansVKDevice& device)
{
    const auto found = std::find_if(m_Entries.begin(), m_Entries.end(),
        [&](const Entry& entry) { return !entry.original && entry.guid == guid; });
    if (found == m_Entries.end() || !found->ticket)
        return {};
    auto texture = std::make_unique<VansTexture>();
    texture->m_TextureType = TEXTURE_2D;
    texture->SetName(found->name);
    device.CommitPreparedResidentTextureAtIdle(*texture, *found->ticket, found->file);
    found->ticket.reset();
    return texture;
}

void VansPendingTextureResidency::CommitAtIdle(VansScene& scene, VansVKDevice& device)
{
    for (const auto& entry : m_Entries)
    {
        if (!entry.original)
            continue;
        auto* texture = static_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(entry.guid));
        if (entry.ticket)
            device.CommitPreparedResidentTextureAtIdle(*texture, *entry.ticket, entry.file);
        else
            device.KeepResidentTextureAtIdle(*texture, entry.file);
    }
    m_Entries.clear();
}

void VansPendingTextureResidency::Cancel(VansVKDevice& device)
{
    for (const auto& entry : m_Entries)
        if (entry.ticket)
            device.DiscardPreparedResidentTexture(*entry.ticket);
    m_Entries.clear();
}

struct VansPreparedTextureResidency::Replacement
{
    VansTexture* target;
    std::variant<std::unique_ptr<VansTexture>, Vans::VansReadFileMetadata> prepared;
};

VansPreparedTextureResidency::VansPreparedTextureResidency() = default;
VansPreparedTextureResidency::~VansPreparedTextureResidency() = default;

void VansPreparedTextureResidency::CommitAtIdle(VansScene& scene)
{
    for (const auto& replacement : m_Replacements)
    {
        if (const auto* file = std::get_if<Vans::VansReadFileMetadata>(&replacement.prepared))
            scene.GetRuntimeResourceDevice()->KeepResidentTextureAtIdle(*replacement.target, *file);
        else
            scene.CommitResidentTextureAtIdle(*replacement.target, *std::get<std::unique_ptr<VansTexture>>(replacement.prepared));
    }
    m_Replacements.clear();
}

bool VansSceneProjectResourceBuilder::LoadTextures(VansScene& scene,
    const std::vector<Vans::VansSceneTextureResourceRequest>& textures,
    const Vans::VansSceneResourceLoadContext& loadContext,
    VansVKDevice* vkDevice,
    bool includeDefaultTextureSet)
{
    if (!vkDevice)
        return false;
    VansPreparedTextureResidency residency;
    if (!PrepareTexturesAtIdle(scene, textures, loadContext, *vkDevice, includeDefaultTextureSet, residency))
        return false;
    residency.CommitAtIdle(scene);
    return true;
}

bool VansSceneProjectResourceBuilder::PrepareTexturesAtIdle(VansScene& scene,
    const std::vector<Vans::VansSceneTextureResourceRequest>& textures,
    const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device,
    bool includeDefaultTextureSet, VansPreparedTextureResidency& residency)
{
    struct PendingCookedTexture
    {
        std::unique_ptr<VansTexture> texture;
        VansTexture* promote = nullptr;
        std::string assetGuid;
        std::vector<std::uint8_t> storage;
        VansTextureMipChainUpload upload{};
    };
    struct CancelUnpublishedStream
    {
        VansVKDevice* device;
        void operator()(VansTexture* texture) const
        {
            device->UnregisterTextureStream(*texture);
            delete texture;
        }
    };
    struct PendingStream
    {
        std::unique_ptr<VansTexture, CancelUnpublishedStream> texture;
        const std::string& guid;
    };
    std::vector<std::unique_ptr<PendingCookedTexture>> pendingCookedTextures;
    std::vector<PendingStream> pendingStreams;
    pendingCookedTextures.reserve(textures.size());
    VkDeviceSize cookedAllocationBytes = 0;
    std::size_t sourceFallbackCount = 0;

    if (includeDefaultTextureSet)
    {
        for (const char* name : { "defaultAlbedo", "defaultMetal", "defaultRoughness", "defaultAo",
            "defaultNormal", "defaultSkinCavity", "defaultSkinMask" })
            ImportDefaultTexture(scene, name, device, false);
    }

	for (const auto& sceneTexture : textures)
	{
        using Fallback = Vans::VansTextureStreamFallback;
        auto* existing = dynamic_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(sceneTexture.assetGuid));
        const bool promote = existing && VansVKDevice::GetTextureStreamHandle(*existing) &&
            sceneTexture.streamFallback == Fallback::None;
        if (sceneTexture.streamFallback != Fallback::None)
        {
            auto texture = std::make_unique<VansTexture>();
            texture->m_TextureType = TEXTURE_2D;
            texture->SetName(sceneTexture.name);
            if (RegisterTextureStream(scene, *texture, sceneTexture, loadContext, device))
            {
                std::unique_ptr<VansTexture, CancelUnpublishedStream> pending(
                    texture.release(), { &device });
                pendingStreams.push_back({ std::move(pending), sceneTexture.assetGuid });
                continue;
            }
        }
        Vans::VansResolvedSceneResourcePath resolved = loadContext.ResolveTexture(sceneTexture);
		if (!resolved.valid)
		{
			VANS_LOG_ERROR("[SceneResource] Texture '" << sceneTexture.name
				<< "' cannot be resolved from asset index: " << resolved.error);
			return false;
		}
        std::string texturePath = resolved.sourcePath.string();
        auto texture = std::make_unique<VansTexture>();
        texture->m_TextureType  = static_cast<TextureType>(sceneTexture.textureType);
        bool isSRGB             = sceneTexture.srgb;
        switch (texture->m_TextureType)
        {
        case TEXTURE_2D:
        {
            VansTexture::TextureLoadDesc desc = BuildTextureLoadDesc(
                texturePath,
                isSRGB,
                sceneTexture.useCompress,
                sceneTexture.needMip,
                sceneTexture.precision,
                sceneTexture.importChannel,
                sceneTexture.addressMode,
                resolved.artifactFile ? resolved.artifactPath.string() : std::string{},
				sceneTexture.retainRgba8Pixels,
				sceneTexture.maxResidentDimension);
            desc.cookedFile = std::move(resolved.artifactFile);
            if (promote && desc.cookedFile && desc.needMip && !desc.retainRgba8Pixels && desc.precision == LOW_PRES_8)
            {
                const auto file = desc.cookedFile.Metadata();
                if (device.CanKeepStreamedTexture(*existing, file, desc.maxResidentDimension,
                    desc.isSRGB, desc.useCompress, desc.importChannel, desc.addressMode))
                {
                    residency.m_Replacements.push_back({existing, file});
                    continue;
                }
            }
            auto pending = std::make_unique<PendingCookedTexture>();
            pending->assetGuid = sceneTexture.assetGuid;
			VansVKImageCreationOptions imageOptions;
			bool budgetDenied = false;
			if (promote)
			{
				imageOptions.heapReserveBytes = VansVKMemoryAllocator::StreamingHeapReserveBytes;
				imageOptions.budgetDenied = &budgetDenied;
			}
			if (resolved.artifactAvailable &&
				texture->TryPrepareCookedBatchUpload(device, desc, pending->upload, pending->storage, imageOptions))
            {
                texture->SetName(sceneTexture.name);
                pending->texture = std::move(texture);
                pending->promote = promote ? existing : nullptr;
                pendingCookedTextures.push_back(std::move(pending));
                continue;
            }
			if (resolved.cookedOnly || promote)
			{
				VANS_LOG_ERROR("[SceneResource] " << (budgetDenied ? "Texture exceeds available heap budget: " :
					"Could not prepare required cooked texture: ") << sceneTexture.name);
				return false;
			}
            desc.cookedFile = {};
            desc.cookedPath.clear();
            LoadTexture2DFromDesc(*texture, device, desc);
            ++sourceFallbackCount;
            break;
        }
        case TEXTURE_CUBE:
			texture->LoadCubeTexture(device.GetCommandBuffer(), texturePath, isSRGB,
				sceneTexture.maxResidentDimension);
            break;
        default:
            break;
        }
        texture->SetName(sceneTexture.name);
        scene.AddTextureAsset(texture.get(), sceneTexture.assetGuid);
        texture.release();
    }

    if (!pendingCookedTextures.empty())
    {
        std::vector<VansTextureMipChainUpload> uploads;
        uploads.reserve(pendingCookedTextures.size());
        for (const auto& pending : pendingCookedTextures)
        {
            pending->upload.data = pending->storage.data();
            uploads.push_back(pending->upload);
        }

        if (!device.SubmitTextureMipChainUploadBatch(device.GetCommandBuffer(), uploads))
        {
			VANS_LOG_ERROR("[TextureBatchUpload] Batch upload failed; texture batch will not be published");
			return false;
        }

        for (const auto& pending : pendingCookedTextures)
        {
            cookedAllocationBytes += pending->texture->GetImage().GetAllocationSize();
            if (pending->promote)
                residency.m_Replacements.push_back({pending->promote, std::move(pending->texture)});
            else
            {
                scene.AddTextureAsset(pending->texture.get(), pending->assetGuid);
                pending->texture.release();
            }
        }
    }

    for (auto& pending : pendingStreams)
    {
        scene.AddTextureAsset(pending.texture.get(), pending.guid);
        pending.texture.release();
    }
    VANS_LOG("[TextureBatchUpload] Prepared " << pendingCookedTextures.size()
        << " cooked 2D textures, fallback=" << sourceFallbackCount << ", streamed=" << pendingStreams.size()
        << ", cookedAllocationBytes=" << cookedAllocationBytes);
	return true;
}

void VansSceneProjectResourceBuilder::ImportDefaultTexture(
	VansScene& scene,
	const std::string& name,
	VansVKDevice& vkDevice,
	bool isSRGB)
{
    VansTexture* defaultMetalTexture = new VansTexture();
    defaultMetalTexture->m_TextureType = TEXTURE_2D;
    const auto pixel=Vans::DefaultMaterialTexturePixel(name);
    defaultMetalTexture->LoadFromMemory(
		vkDevice.GetCommandBuffer(),
        pixel.data(),
        pixel.size(),
        1,
        1,
        isSRGB ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM,
        VK_SAMPLER_ADDRESS_MODE_REPEAT);
    defaultMetalTexture->SetName(name);
    scene.AddTextureAsset(defaultMetalTexture);
}

VansSceneTextureUsageCollector::VansSceneTextureUsageCollector(const VansScene& scene,
    const VansRenderViewSnapshot& view, std::vector<VansTextureStreamDemand>& output)
    : m_View(view), m_Output(output)
{
    if (scene.HasProjectTextureStreams())
        m_Frustum.emplace(view.projection * view.view);
}

void VansSceneTextureUsageCollector::Observe(const VansRenderNode& node,const VansMesh* mesh,
    const VansRenderMainCameraCullInput& visibility) const
{
    if (!m_Frustum || visibility.cullClass != VansMainCameraCullClass::Opaque ||
        !node.m_Material || node.m_Material->m_MaterialType != VAN_PBR)
        return;
    const auto& material = *static_cast<const VansPBRMaterial*>(node.m_Material);
    std::array<VansTextureStreamHandle, 5> handles{};
    std::size_t count = 0;
    for (const auto* texture : {material.m_BaseColorTexture, material.m_NormalTexture,
        material.m_MetalTexture, material.m_RoughnessTexture, material.m_AoTexture})
        if (const auto handle = texture ? VansVKDevice::GetTextureStreamHandle(*texture) : 0)
            handles[count++] = handle;
    if (count == 0)
        return;
    const auto dimension = EstimateTextureStreamDimension(visibility.bounds, m_View, *m_Frustum,
        mesh ? mesh->GetPrimaryUvSpan() : 1.0f);
    if (dimension != 0)
        for (std::size_t i = 0; i < count; ++i)
            m_Output.push_back({handles[i], dimension});
}

namespace
{
std::set<std::pair<std::string, bool>> CollectImportedTexturePaths(
    VansScene& scene, const Vans::VansSceneRenderNodeConfigs& renderers)
{
    std::set<std::pair<std::string, bool>> paths;
    for (const auto& renderer : renderers)
    {
        const auto* mesh = static_cast<VansMesh*>(scene.FindMeshAsset(renderer.mesh));
        if (!mesh || !mesh->m_IsMultiMesh)
            continue;
        const auto collect = [&](std::size_t index, bool expanded)
        {
            auto* submesh = mesh->m_SubMeshes[index];
            if (!submesh || submesh->GetMeshVertexCount() == 0 || submesh->GetIndexCount() < 3 ||
                !renderer.materials.Resolve(static_cast<std::uint32_t>(index), expanded).empty())
                return;
            const auto slots = mesh->GetSubmeshMaterialInfo(index).BoundTexturePaths();
            for (std::size_t i = 0; i < slots.size(); ++i)
                if (slots[i] && !slots[i]->empty())
                    paths.emplace(*slots[i], i == 0);
        };
        if (renderer.submesh)
        {
            if (*renderer.submesh < mesh->m_SubMeshes.size())
                collect(*renderer.submesh, false);
        }
        else
        {
            for (std::size_t i = 0; i < mesh->m_SubMeshes.size(); ++i)
                collect(i, true);
        }
    }
    return paths;
}

bool MakeFixedTextureRequest(const Vans::VansAssetRecord& record, const Vans::VansAssetObjectRepository& repository,
    Vans::VansSceneTextureResourceRequest& request, std::string& error)
{
    const auto meta = repository.ResolveLatest<Vans::VansAssetMeta>(record.guid);
    request.name = request.assetGuid = record.guid.ToString();
    request.path = record.sourcePath.string();
    request.artifactPath = record.artifactPath.string();
    if (!meta)
    {
        error = "Missing texture import settings: " + request.assetGuid;
        return false;
    }
    return Vans::VansSceneAssetDependencyBuilder::ApplyTextureImportSettings(request, *meta, error);
}

std::optional<Vans::VansAssetRecord> FindIndexedImportedTexture(const std::string& path, bool srgb)
{
    const auto& project = Vans::VansProjectManager::Get();
    const auto* database = project.GetAssetDatabase();
    if (!database)
        return std::nullopt;
    auto record = database->Find(std::filesystem::path(path));
    if (!record)
        if (const auto* builtIn = project.GetBuiltInAssetDatabase())
            record = builtIn->Find(std::filesystem::path(path));
    if (!record || record->type != Vans::VansAssetType::Texture || record->state == Vans::VansAssetState::Missing ||
        record->sourcePath.extension() == ".cubemap" || !record->textureImport.available ||
        record->textureImport.linear == srgb)
        return std::nullopt;
    return record;
}
}

bool VansSceneProjectResourceBuilder::IncludeImportedModelTextures(VansScene& scene,
    const Vans::VansSerializedValue& document, std::vector<Vans::VansSceneTextureResourceRequest>& textures,
    std::string& error)
{
    const auto renderers = Vans::VansSceneRuntimeProjection::ProjectModelRenderers(document);
    const auto paths = CollectImportedTexturePaths(scene, renderers);
    if (paths.empty())
        return true;
    std::unordered_map<std::string, std::size_t> textureIndices;
    textureIndices.reserve(textures.size() + paths.size());
    for (std::size_t i = 0; i < textures.size(); ++i)
        textureIndices.emplace(textures[i].assetGuid, i);
    const auto& repository = Vans::VansProjectManager::Get().GetAssetObjectRepository();
    for (const auto& [path, srgb] : paths)
    {
        const auto record = FindIndexedImportedTexture(path, srgb);
        if (!record)
            continue;
        const auto [found, added] = textureIndices.emplace(record->guid.ToString(), textures.size());
        if (!added)
        {
            textures[found->second].streamFallback = Vans::VansTextureStreamFallback::None;
            continue;
        }
        Vans::VansSceneTextureResourceRequest request;
        if (!MakeFixedTextureRequest(*record, repository, request, error))
            return false;
        textures.push_back(std::move(request));
    }
    return true;
}

bool VansSceneProjectResourceBuilder::ResolveImportedTextureForBinding(VansScene& scene,
    const std::string& path, bool srgb, VansTexture*& texture, std::string& error)
{
    if (const auto record = FindIndexedImportedTexture(path, srgb))
    {
        const auto guid = record->guid.ToString();
        const auto access = scene.IsSceneReady() ? FixedTextureAccess::Prepared : FixedTextureAccess::AllowColdLoad;
        texture = ResolveFixedTextureForBinding(scene, guid, access);
        if (!texture)
            error = "Imported model texture is not ready for binding: " + guid;
        return texture != nullptr;
    }
    texture = LoadOrGetTexture(scene, path, srgb);
    return true;
}

VansTexture* VansSceneProjectResourceBuilder::ResolveFixedTextureForBinding(VansScene& scene,
    const std::string& guid, FixedTextureAccess access)
{
    const auto published = [&]
    {
        return static_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(guid));
    };
    auto* texture = published();
    if (!texture && access == FixedTextureAccess::AllowColdLoad)
    {
        Vans::VansAssetGuid identity;
        if (!Vans::VansAssetGuid::TryParse(guid, identity))
            return nullptr;
        auto& project = Vans::VansProjectManager::Get();
        const auto record = project.FindAssetRecord(identity);
        if (!record || record->type != Vans::VansAssetType::Texture || record->state == Vans::VansAssetState::Missing)
            return nullptr;
        Vans::VansSceneTextureResourceRequest request;
        std::string error;
        if (!MakeFixedTextureRequest(*record, project.GetAssetObjectRepository(), request, error))
            return nullptr;
        const auto context = Vans::VansSceneResourceLoadContext::ForEditor(
            project.GetProjectRootPath(), project.GetPathResolver().GetEngineRoot(), {*record});
        if (!LoadTextures(scene, {request}, context, scene.GetRuntimeResourceDevice(), false))
            return nullptr;
        texture = published();
    }
    // 已在流送池里的资源由资源投影事务异步准备完整图像。
    if (!texture || VansVKDevice::GetTextureStreamHandle(*texture) || !texture->GetImage().GetImageView() ||
        !texture->GetImage().GetSampler())
        return nullptr;
    return texture;
}

VansTexture* VansSceneProjectResourceBuilder::LoadOrGetTexture(VansScene& scene, const std::string& absPath, bool isSRGB)
{
    if (absPath.empty())
        return nullptr;

    // 外部源图按完整路径和采样颜色空间查找。
    const auto path = std::filesystem::path(absPath).lexically_normal();
    const std::string texName = path.generic_string() + (isSRGB ? "#srgb" : "#linear");

    // Check if already loaded
    VansTexture* existing = static_cast<VansTexture*>(scene.GetTextureAsset(texName));
    if (existing)
        return existing;

    // Check if the file exists on disk
    if (!std::filesystem::exists(absPath))
    {
        VANS_LOG_WARN("[LoadOrGetTexture] Texture file not found: " << absPath);
        return nullptr;
    }

    VansVKDevice* vkDevice = scene.GetRuntimeResourceDevice();

    if (!vkDevice)
    {
        VANS_LOG_WARN("[LoadOrGetTexture] Cannot load texture without runtime Vulkan device: " << absPath);
        return nullptr;
    }

    VansTexture* texture = new VansTexture();
    texture->m_TextureType = TEXTURE_2D;
    std::string cookedPath;
	std::string sourcePath = absPath;
	std::uint32_t maxResidentDimension = 0;
	if (const auto record = Vans::VansProjectManager::Get().FindAssetRecordByPath(std::filesystem::path(absPath)))
	{
		maxResidentDimension = record->textureImport.maxResidentDimension;
		if (const auto cacheResult = EnsureEditorTextureArtifact(record->guid.ToString()))
		{
			if (cacheResult->HasArtifact())
				cookedPath = cacheResult->artifactPath.string();
		}
		else
		{
			cookedPath = record->artifactPath.string();
		}
		if (!record->sourcePath.empty())
			sourcePath = record->sourcePath.string();
	}
	LoadTexture2DFromDesc(*texture, *vkDevice,
		BuildTextureLoadDesc(sourcePath, isSRGB, true, true, "low8", 4, "repeat", cookedPath,
			false, maxResidentDimension));
    texture->SetName(texName);
    scene.AddTextureAsset(texture);

    VANS_LOG("[LoadOrGetTexture] Loaded texture: " << texName << " from " << absPath);
    return texture;
}

}
