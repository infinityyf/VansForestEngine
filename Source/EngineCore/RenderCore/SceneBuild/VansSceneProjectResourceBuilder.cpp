#include "../../IOCore/VansReadFile.h"
#include "VansSceneProjectResourceBuilder.h"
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
#include <limits>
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

VansTexture::TextureLoadDesc BuildTextureLoadDesc(const Vans::VansSceneTextureResourceRequest& request)
{
    VansTexture::TextureLoadDesc desc;
    desc.path = request.path;
    desc.cookedPath = request.artifactPath;
    desc.isSRGB = request.srgb;
    desc.useCompress = request.useCompress;
    desc.needMip = request.needMip;
    desc.precision = ParseTexturePrecision(request.precision, LOW_PRES_8);
    desc.importChannel = request.importChannel;
    desc.addressMode = ParseSamplerAddressMode(request.addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    desc.retainRgba8Pixels = request.retainRgba8Pixels;
    desc.maxResidentDimension = request.maxResidentDimension;
    desc.mips = request.mips;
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

std::filesystem::path ResolvePathUnderPrefix(const std::string& pathPrefix, const std::string& path)
{
    std::filesystem::path fsPath(path);
    if (fsPath.is_absolute())
        return fsPath;
    return std::filesystem::path(pathPrefix) / fsPath;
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
		const bool importTangent = sceneMesh.uploadGpu;
		const bool rayTracing = sceneMesh.uploadGpu && sceneMesh.supportRayTracing && vkDevice->SupportsRayTracing();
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
    std::string worldShadowError;
    if(!scene.PrepareWorldShadowShaders(worldShadowError))
    {
        VANS_LOG_ERROR("[SceneResources] " << worldShadowError);
        return false;
    }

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

    const auto address = ParseSamplerAddressMode(request.addressMode, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    return device.RegisterTextureStream(texture,
        { location->locator, location->artifactPath, request.maxResidentDimension },
        request.srgb, request.useCompress, request.importChannel, address, *scene.GetMaterialManager());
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
        const Vans::VansSceneTextureResourceRequest* streamRequest = nullptr;
        std::vector<std::uint8_t> storage;
        VansTextureMipChainUpload upload{};
    };
    std::vector<std::unique_ptr<PendingCookedTexture>> pendingCookedTextures;
    pendingCookedTextures.reserve(textures.size());
    VkDeviceSize cookedAllocationBytes = 0;
    std::size_t sourceFallbackCount = 0;
    std::size_t streamCount = 0;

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
        const bool stream = sceneTexture.streamFallback != Fallback::None;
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
            auto desc = BuildTextureLoadDesc(sceneTexture);
            desc.path = texturePath;
            desc.cookedPath = resolved.artifactFile ? resolved.artifactPath.string() : std::string{};
            desc.cookedFile = std::move(resolved.artifactFile);
            // 首次发布必须已有原纹理的语义尾链，不能让世界 GI 先捕获默认白图。
            // 流送注册仍使用作者原始上限，后续可见时能够升级完整细节。
            if (stream)
            {
                const auto tail = VansTextureStreamingLimits{}.tailDimension;
                desc.maxResidentDimension = sceneTexture.maxResidentDimension
                    ? (std::min)(sceneTexture.maxResidentDimension, tail) : tail;
            }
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
            pending->streamRequest = stream ? &sceneTexture : nullptr;
			VansVKImageCreationOptions imageOptions;
			bool budgetDenied = false;
			if (promote)
			{
				imageOptions.heapReserveBytes = VansVKMemoryAllocator::StreamingHeapReserveBytes;
				imageOptions.budgetDenied = &budgetDenied;
			}
			if (resolved.artifactAvailable &&
				texture->TryPrepareMipChainUpload(device, desc, pending->upload, pending->storage, imageOptions))
            {
                texture->SetName(sceneTexture.name);
                pending->texture = std::move(texture);
                pending->promote = promote ? existing : nullptr;
                pendingCookedTextures.push_back(std::move(pending));
                continue;
            }
			if (resolved.cookedOnly || promote || stream)
			{
				VANS_LOG_ERROR("[SceneResource] " << (budgetDenied ? "Texture exceeds available heap budget: " :
					"Could not prepare required cooked texture: ") << sceneTexture.name);
				return false;
			}
            desc.cookedFile = {};
            desc.cookedPath.clear();
            if (!texture->LoadTexture(device.GetCommandBuffer(), desc))
                return false;
            texture->GetImage().SetAllocationDiagnosticName(("Texture/Source2D/" + sceneTexture.assetGuid).c_str());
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
                if (pending->streamRequest)
                {
                    if (!RegisterTextureStream(scene, *pending->texture, *pending->streamRequest, loadContext, device))
                    {
                        VANS_LOG_ERROR("[TextureStreaming] Could not admit prepared tail: " << pending->assetGuid);
                        return false;
                    }
                    ++streamCount;
                }
                scene.AddTextureAsset(pending->texture.get(), pending->assetGuid);
                pending->texture.release();
            }
        }
    }

    VANS_LOG("[TextureBatchUpload] Prepared " << pendingCookedTextures.size()
        << " cooked 2D textures, fallback=" << sourceFallbackCount << ", streamed=" << streamCount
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
    : m_View(view), m_TextureLimit(scene.TextureDetailLimit()), m_DensityScale(scene.TextureDensityScale()), m_Output(output)
{
    if (scene.HasProjectTextureStreams())
        m_Frustum.emplace(view.projection * view.view);
}

void VansSceneTextureUsageCollector::Observe(const VansRenderNode& node,
    VansMainCameraCullClass cullClass, const VansRenderBounds& bounds) const
{
    if (!m_Frustum || cullClass != VansMainCameraCullClass::Opaque ||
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
    float maxScale = 0.0f;
    const auto generation = node.GetTransformBindingGeneration();
    if (generation && Vans::VansTransformStore::IsAllocated(node.m_TransformID) &&
        Vans::VansTransformStore::GetGeneration(node.m_TransformID) == generation)
    {
        const auto scale = glm::abs(Vans::VansTransformStore::Read(node.m_TransformID).m_Scale);
        maxScale = (std::max)({scale.x, scale.y, scale.z});
    }
    auto demand = ProjectTextureDemand(bounds, m_View, *m_Frustum,
        node.m_Mesh ? node.m_Mesh->TextureUnitsPerUV() : glm::vec2(0.0f), maxScale * m_DensityScale);
    demand.detailLimit = m_TextureLimit;
    if (!demand.dimension) return;
    for (std::size_t i = 0; i < count; ++i)
    {
        demand.texture = handles[i];
        m_Output.push_back(demand);
    }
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

std::optional<Vans::VansAssetRecord> FindIndexedImportedTexture(
    const Vans::VansProjectManager& project, const std::string& path, bool srgb)
{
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
    const Vans::VansProjectManager& project, const Vans::VansSerializedValue& document, std::vector<Vans::VansSceneTextureResourceRequest>& textures,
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
    const auto& repository = project.GetAssetObjectRepository();
    for (const auto& [path, srgb] : paths)
    {
        const auto record = FindIndexedImportedTexture(project, path, srgb);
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
    if (const auto record = FindIndexedImportedTexture(Vans::VansProjectManager::Get(), path, srgb))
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
    if (!Vans::VansContentIsFile(absPath))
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

    Vans::VansSceneTextureResourceRequest request;
    request.path = absPath;
    if (const auto record = Vans::VansProjectManager::Get().FindAssetRecordByPath(path);
        record && record->textureImport.available)
    {
        request.ApplyImportSettings(record->textureImport);
        if (!record->sourcePath.empty())
            request.path = record->sourcePath.string();
        // An explicit color-space override needs its own mip filtering, not a differently encoded cache.
        if (request.srgb == isSRGB)
        {
            const auto cache = EnsureEditorTextureArtifact(record->guid.ToString());
            if (!cache || cache->HasArtifact())
                request.artifactPath = (cache ? cache->artifactPath : record->artifactPath).string();
        }
    }
    request.srgb = isSRGB;
    auto texture = std::make_unique<VansTexture>();
    texture->m_TextureType = TEXTURE_2D;
    auto desc = BuildTextureLoadDesc(request);
    if (!texture->LoadTexture(vkDevice->GetCommandBuffer(), desc))
        return nullptr;
    texture->SetName(texName);
    scene.AddTextureAsset(texture.get());
    return texture.release();
}

}
