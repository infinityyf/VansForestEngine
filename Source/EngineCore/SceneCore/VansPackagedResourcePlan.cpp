#include "VansPackagedResourcePlan.h"
#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/Storage/VansAssetMetaStorage.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"

#include <cctype>
#include <fstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace Vans
{
namespace
{
	using Json = nlohmann::ordered_json;
	using ContentPathKeys = std::unordered_map<std::string, std::string>;
	constexpr std::uint64_t MaxResourcePlanBytes = 64ull * 1024 * 1024;

	std::string NormalizePathString(const fs::path& path)
	{
		return path.lexically_normal().generic_string();
	}

	bool IsPathUnder(const fs::path& childPath, const fs::path& parentPath)
	{
		const fs::path child = childPath.lexically_normal();
		const fs::path parent = parentPath.lexically_normal();

		auto childIt = child.begin();
		auto parentIt = parent.begin();
		for (; parentIt != parent.end(); ++parentIt, ++childIt)
		{
			if (childIt == child.end())
				return false;
			if (*childIt != *parentIt)
				return false;
		}
		return true;
	}

	std::string MakeStoredPath(const std::string& value, const fs::path& contentRoot)
	{
		if (value.empty())
			return {};

		std::error_code ec;
		const fs::path path(value);
		if (path.is_absolute() && IsPathUnder(path, contentRoot))
		{
			const fs::path relativePath = fs::relative(path, contentRoot, ec);
			if (!ec)
				return NormalizePathString(relativePath);
		}
		return NormalizePathString(path);
	}

	fs::path ValidateIndexedEntry(const std::string& value, ContentPathKeys& pathKeys)
	{
		if (value.empty())
			return {};
		fs::path normalized;
		if (const auto error = VansNormalizeContentEntry(fs::u8path(value), normalized))
			throw std::runtime_error("Invalid packaged asset index entry '" + value + "': " + error.Message());
		const std::string spelling = normalized.generic_u8string();
		std::string key = spelling;
		for (char& ch : key)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		const auto inserted = pathKeys.emplace(std::move(key), spelling);
		if (!inserted.second && inserted.first->second != spelling)
			throw std::runtime_error("Package index entry casing conflicts: '" + inserted.first->second +
				"' and '" + spelling + "'");
		return normalized;
	}

	std::string ResolveIndexedEntry(const std::string& value, const VansDirectoryMount& mount, ContentPathKeys& pathKeys)
	{
		const auto entry = ValidateIndexedEntry(value, pathKeys);
		if (entry.empty())
			return {};
		fs::path path;
		if (const auto error = mount.ResolvePath(entry, path))
			throw std::runtime_error("Cannot resolve packaged asset index entry '" + value + "': " + error.Message());
		return NormalizePathString(path);
	}

	Json EncodeSkeletalImport(const VansSkeletalMeshImportSettings& settings)
	{
		Json json;
		json["bindPoseSource"] = settings.bindPoseSource;
		json["meshNodeTransformPolicy"] = settings.meshNodeTransformPolicy;
		json["rigidAttachmentPolicy"] = settings.rigidAttachmentPolicy;
		json["diagnostics"] = settings.diagnostics;
		json["sourceSkeletonGuid"] = settings.sourceSkeletonGuid;
		json["boneGuidByCanonicalPath"] = settings.boneGuidByCanonicalPath;
		json["legacyFixups"] = Json::object();
		json["legacyFixups"]["repairInvalidIdentityBindPose"] =
			settings.legacyFixups.repairInvalidIdentityBindPose;
		json["legacyFixups"]["remapWeaponAttachmentsToHands"] =
			settings.legacyFixups.remapWeaponAttachmentsToHands;
		json["legacyFixups"]["nearestBoneRigidBind"] =
			settings.legacyFixups.nearestBoneRigidBind;
		return json;
	}

	VansSkeletalMeshImportSettings DecodeSkeletalImport(const Json& json)
	{
		VansSkeletalMeshImportSettings settings;
		if (!json.is_object())
			return settings;

		settings.bindPoseSource = json.value("bindPoseSource", settings.bindPoseSource);
		settings.meshNodeTransformPolicy =
			json.value("meshNodeTransformPolicy", settings.meshNodeTransformPolicy);
		settings.rigidAttachmentPolicy =
			json.value("rigidAttachmentPolicy", settings.rigidAttachmentPolicy);
		settings.diagnostics = json.value("diagnostics", settings.diagnostics);
		settings.sourceSkeletonGuid = json.at("sourceSkeletonGuid").get<std::string>();
		settings.boneGuidByCanonicalPath =
			json.at("boneGuidByCanonicalPath")
				.get<std::unordered_map<std::string, std::string>>();

		if (const auto legacyIt = json.find("legacyFixups");
			legacyIt != json.end() && legacyIt->is_object())
		{
			settings.legacyFixups.repairInvalidIdentityBindPose =
				legacyIt->value(
					"repairInvalidIdentityBindPose",
					settings.legacyFixups.repairInvalidIdentityBindPose);
			settings.legacyFixups.remapWeaponAttachmentsToHands =
				legacyIt->value(
					"remapWeaponAttachmentsToHands",
					settings.legacyFixups.remapWeaponAttachmentsToHands);
			settings.legacyFixups.nearestBoneRigidBind =
				legacyIt->value(
					"nearestBoneRigidBind",
					settings.legacyFixups.nearestBoneRigidBind);
		}
		return settings;
	}

	Json EncodeMesh(const VansSceneMeshResourceRequest& request)
	{
		Json json;
		json["name"] = request.name;
		json["assetGuid"] = request.assetGuid;
		json["supportRayTracing"] = request.supportRayTracing;
		json["uploadGpu"] = request.uploadGpu;
		json["needCpuData"] = request.needCpuData;
		json["scaleFactor"] = request.scaleFactor;
		json["loadMultiMesh"] = request.loadMultiMesh;
		json["skeletalImport"] = EncodeSkeletalImport(request.skeletalImport);
		return json;
	}

	VansSceneMeshResourceRequest DecodeMesh(const Json& json)
	{
		VansSceneMeshResourceRequest request;
		request.name = json.value("name", "");
		request.assetGuid = json.at("assetGuid").get<std::string>();
		request.supportRayTracing = json.value("supportRayTracing", request.supportRayTracing);
		request.uploadGpu = json.at("uploadGpu").get<bool>();
		request.needCpuData = json.value("needCpuData", request.needCpuData);
		if (!request.uploadGpu && (request.supportRayTracing || !request.needCpuData))
			throw std::runtime_error("Invalid CPU-only packaged mesh request");
		request.scaleFactor = json.value("scaleFactor", request.scaleFactor);
		request.loadMultiMesh = json.value("loadMultiMesh", request.loadMultiMesh);
		request.skeletalImport = DecodeSkeletalImport(json.at("skeletalImport"));
		return request;
	}

	Json EncodeTexture(const VansSceneTextureResourceRequest& request)
	{
		Json json;
		json["name"] = request.name;
		json["assetGuid"] = request.assetGuid;
		json["textureType"] = request.textureType;
		json["srgb"] = request.srgb;
		json["useCompress"] = request.useCompress;
		json["needMip"] = request.needMip;
		json["maxResidentDimension"] = request.maxResidentDimension;
		json["precision"] = request.precision;
		json["importChannel"] = request.importChannel;
		json["addressMode"] = request.addressMode;
		json["retainRgba8Pixels"] = request.retainRgba8Pixels;
		json["streamFallback"] = static_cast<int>(request.streamFallback);
		return json;
	}

	VansSceneTextureResourceRequest DecodeTexture(const Json& json)
	{
		VansSceneTextureResourceRequest request;
		request.name = json.value("name", "");
		request.assetGuid = json.at("assetGuid").get<std::string>();
		request.textureType = json.value("textureType", request.textureType);
		request.srgb = json.value("srgb", request.srgb);
		request.useCompress = json.value("useCompress", request.useCompress);
		request.needMip = json.value("needMip", request.needMip);
		request.maxResidentDimension = json.value("maxResidentDimension", request.maxResidentDimension);
		request.precision = json.value("precision", request.precision);
		request.importChannel = json.value("importChannel", request.importChannel);
		request.addressMode = json.value("addressMode", request.addressMode);
		request.retainRgba8Pixels = json.value("retainRgba8Pixels", request.retainRgba8Pixels);
		const int fallback = json.value("streamFallback", 0);
		if (fallback < 0 || fallback > static_cast<int>(VansTextureStreamFallback::Black))
			throw std::runtime_error("Invalid texture stream fallback in resource plan");
		request.streamFallback = static_cast<VansTextureStreamFallback>(fallback);
		return request;
	}

	Json EncodeAudio(const VansSceneAudioResourceRequest& request)
	{
		Json json;
		json["name"] = request.name;
		json["assetGuid"] = request.assetGuid;
		json["playMode"] = request.playMode;
		json["loop"] = request.loop;
		json["autoPlay"] = request.autoPlay;
		json["volume"] = request.volume;
		json["pitch"] = request.pitch;
		json["spatial"] = request.spatial;
		json["referenceDistance"] = request.referenceDistance;
		json["maxDistance"] = request.maxDistance;
		json["rolloff"] = request.rolloff;
		json["attenuationMode"] = request.attenuationMode;
		json["reverbSend"] = request.reverbSend;
		json["bus"] = request.bus;
		json["lowpassHighFrequencyGain"] = request.lowpassHighFrequencyGain;
		return json;
	}

	VansSceneAudioResourceRequest DecodeAudio(const Json& json)
	{
		VansSceneAudioResourceRequest request;
		request.name = json.value("name", "");
		request.assetGuid = json.at("assetGuid").get<std::string>();
		request.playMode = json.value("playMode", request.playMode);
		request.loop = json.value("loop", request.loop);
		request.autoPlay = json.value("autoPlay", request.autoPlay);
		request.volume = json.value("volume", request.volume);
		request.pitch = json.value("pitch", request.pitch);
		request.spatial = json.value("spatial", request.spatial);
		request.referenceDistance = json.value("referenceDistance", request.referenceDistance);
		request.maxDistance = json.value("maxDistance", request.maxDistance);
		request.rolloff = json.value("rolloff", request.rolloff);
		request.attenuationMode = json.value("attenuationMode", request.attenuationMode);
		request.reverbSend = json.value("reverbSend", request.reverbSend);
		request.bus = json.value("bus", request.bus);
		request.lowpassHighFrequencyGain =
			json.value("lowpassHighFrequencyGain", request.lowpassHighFrequencyGain);
		return request;
	}

	Json EncodeVideo(const VansSceneVideoResourceRequest& request)
	{
		Json json;
		json["name"] = request.name;
		json["assetGuid"] = request.assetGuid;
		json["loop"] = request.loop;
		json["autoplay"] = request.autoplay;
		json["srgb"] = request.srgb;
		return json;
	}

	VansSceneVideoResourceRequest DecodeVideo(const Json& json)
	{
		VansSceneVideoResourceRequest request;
		request.name = json.value("name", "");
		request.assetGuid = json.at("assetGuid").get<std::string>();
		request.loop = json.value("loop", request.loop);
		request.autoplay = json.value("autoplay", request.autoplay);
		request.srgb = json.value("srgb", request.srgb);
		return request;
	}

	Json EncodeShader(const VansSceneShaderResourceRequest& request)
	{
		Json json;
		json["name"] = request.name;
		json["assetGuid"] = request.assetGuid;
		json["source"] = request.source;
		json["kind"] = request.kind;
		json["pushConstantSize"] = request.pushConstantSize;
		json["depthTest"] = request.depthTest;
		json["depthWrite"] = request.depthWrite;
		json["depthCompare"] = request.depthCompare;
		json["cull"] = request.cull;
		json["alphaBlend"] = request.alphaBlend;
		json["decalBlend"] = request.decalBlend;
		json["additiveBlend"] = request.additiveBlend;
		json["additiveBlendAttachmentMask"] = request.additiveBlendAttachmentMask;
		json["premultipliedAlphaBlend"] = request.premultipliedAlphaBlend;
		json["colorAttachmentCount"] = request.colorAttachmentCount;
		json["colorAttachmentBlends"] = request.colorAttachmentBlends;
		json["polygonMode"] = request.polygonMode;
		json["frontFace"] = request.frontFace;
		json["primitiveTopology"] = request.primitiveTopology;
		json["patchControlPoints"] = request.patchControlPoints;
		json["renderPath"] = request.renderPath;
		json["stages"] = request.stages;
		json["materialPasses"] = request.materialPasses;
		return json;
	}

	VansSceneShaderResourceRequest DecodeShader(const Json& json)
	{
		VansSceneShaderResourceRequest request;
		request.name = json.value("name", "");
		request.assetGuid = json.at("assetGuid").get<std::string>();
		request.source = json.value("source", "");
		request.kind = json.value("kind", request.kind);
		request.pushConstantSize = json.value("pushConstantSize", request.pushConstantSize);
		request.depthTest = json.value("depthTest", request.depthTest);
		request.depthWrite = json.value("depthWrite", request.depthWrite);
		request.depthCompare = json.value("depthCompare", request.depthCompare);
		request.cull = json.value("cull", request.cull);
		request.alphaBlend = json.value("alphaBlend", request.alphaBlend);
		request.decalBlend = json.value("decalBlend", request.decalBlend);
		request.additiveBlend = json.value("additiveBlend", request.additiveBlend);
		request.additiveBlendAttachmentMask = json.value("additiveBlendAttachmentMask", request.additiveBlendAttachmentMask);
		request.premultipliedAlphaBlend = json.value("premultipliedAlphaBlend", request.premultipliedAlphaBlend);
		request.colorAttachmentCount = json.value("colorAttachmentCount", request.colorAttachmentCount);
		request.colorAttachmentBlends = json.value("colorAttachmentBlends", std::vector<std::string>{});
		request.polygonMode = json.value("polygonMode", request.polygonMode);
		request.frontFace = json.value("frontFace", request.frontFace);
		request.primitiveTopology = json.value("primitiveTopology", request.primitiveTopology);
		request.patchControlPoints = json.value("patchControlPoints", request.patchControlPoints);
		request.renderPath = json.value("renderPath", request.renderPath);
		request.stages = json.value("stages", request.stages);
		request.materialPasses = json.value("materialPasses", request.materialPasses);
		return request;
	}

	Json EncodeAssetIndexRecord(const VansPackagedAssetIndexRecord& record, const fs::path& contentRoot)
	{
		Json json;
		json["guid"] = record.guid;
		json["type"] = record.type;
		json["authoringPath"] = MakeStoredPath(record.authoringPath, contentRoot);
		json["artifactPath"] = MakeStoredPath(record.artifactPath, contentRoot);
		json["metaPath"] = MakeStoredPath(record.metaPath, contentRoot);
		json["artifactFormat"] = record.artifactFormat;
		json["sourceHash"] = record.sourceHash;
		json["metaHash"] = record.metaHash;
		json["missing"] = record.missing;
		return json;
	}

	VansPackagedAssetIndexRecord DecodeAssetIndexRecord(
		const Json& json, const VansDirectoryMount& mount, ContentPathKeys& pathKeys)
	{
		VansPackagedAssetIndexRecord record;
		record.guid = json.value("guid", "");
		record.type = json.value("type", "");
		record.authoringPath = ResolveIndexedEntry(json.value("authoringPath", ""), mount, pathKeys);
		record.artifactPath = ResolveIndexedEntry(json.value("artifactPath", ""), mount, pathKeys);
		record.metaPath = ResolveIndexedEntry(json.at("metaPath").get<std::string>(), mount, pathKeys);
		record.artifactFormat = json.at("artifactFormat").get<std::string>();
		record.sourceHash = json.value("sourceHash", static_cast<std::uint64_t>(0));
		record.metaHash = json.value("metaHash", static_cast<std::uint64_t>(0));
		record.missing = json.value("missing", record.missing);
		return record;
	}
}

const char* VansPackagedResourcePlanIO::DefaultRelativePath()
{
	return "Library/Package/ResourcePlan.json";
}

bool VansPackagedResourcePlanIO::Save(
	const fs::path& path,
	const VansPackagedResourcePlan& plan,
	const fs::path& sourceContentRoot,
	std::string& error)
{
	try
	{
		Json root;
		root["format"] = "ForestPackagedResourcePlan";

		Json resourcePlan;
		resourcePlan["includeDefaultTextureSet"] = plan.resourcePlan.includeDefaultTextureSet;
		resourcePlan["loadRegisteredShaders"] = plan.resourcePlan.loadRegisteredShaders;
		resourcePlan["materialGuids"] = plan.resourcePlan.materialGuids;

		resourcePlan["meshes"] = Json::array();
		for (const auto& mesh : plan.resourcePlan.meshes)
			resourcePlan["meshes"].push_back(EncodeMesh(mesh));

		resourcePlan["textures"] = Json::array();
		for (const auto& texture : plan.resourcePlan.textures)
			resourcePlan["textures"].push_back(EncodeTexture(texture));

		resourcePlan["shaders"] = Json::array();
		for (const auto& shader : plan.resourcePlan.shaders)
			resourcePlan["shaders"].push_back(EncodeShader(shader));

		resourcePlan["audios"] = Json::array();
		for (const auto& audio : plan.resourcePlan.audios)
			resourcePlan["audios"].push_back(EncodeAudio(audio));

		resourcePlan["videos"] = Json::array();
		for (const auto& video : plan.resourcePlan.videos)
			resourcePlan["videos"].push_back(EncodeVideo(video));
		for (const auto& volume : plan.resourcePlan.sparseVolumes)
			resourcePlan["sparseVolumes"].push_back(volume.assetGuid);

		root["resourcePlan"] = std::move(resourcePlan);
		root["resourcePlan"]["projectRenderPasses"] = Json::array();
		for (const auto& pass : plan.resourcePlan.projectRenderPasses)
			root["resourcePlan"]["projectRenderPasses"].push_back({{"guid", pass.guid.ToString()},
				{"definition", EncodeSerializedValueJson<Json>(WriteRenderPassAsset(pass.definition))}});
		root["runtimeAssetBindings"] = plan.runtimeAssetBindings;
		root["assetIndex"] = Json::array();
		ContentPathKeys pathKeys;
		for (const auto& record : plan.assetIndex)
		{
			Json encoded = EncodeAssetIndexRecord(record, sourceContentRoot);
			for (const char* field : { "authoringPath", "artifactPath", "metaPath" })
				ValidateIndexedEntry(encoded.at(field).get<std::string>(), pathKeys);
			root["assetIndex"].push_back(std::move(encoded));
		}

		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		if (ec)
		{
			error = "Cannot create packaged resource plan directory: " + path.parent_path().string();
			return false;
		}

		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file)
		{
			error = "Cannot write packaged resource plan: " + path.string();
			return false;
		}
		file << root.dump(2) << '\n';
		return true;
	}
	catch (const std::exception& exception)
	{
		error = exception.what();
		return false;
	}
}

bool VansPackagedResourcePlanIO::Load(
	const fs::path& entry,
	const VansDirectoryMount& contentMount,
	VansPackagedResourcePlan& outPlan,
	std::string& error)
{
	try
	{
		std::string bytes;
		if (const auto readError = contentMount.ReadAll(entry, bytes, MaxResourcePlanBytes))
		{
			error = "Cannot read packaged resource plan: " + entry.u8string() + " (" + readError.Message() + ")";
			return false;
		}

		const Json root = Json::parse(bytes);
		if (root.value("format", "") != "ForestPackagedResourcePlan")
		{
			error = "Unsupported packaged resource plan format: " + root.value("format", "");
			return false;
		}

		VansPackagedResourcePlan loaded;
		loaded.contentMount = contentMount;
		const Json& resourcePlan = root.at("resourcePlan");
		loaded.resourcePlan.materialGuids = resourcePlan.at("materialGuids").get<std::vector<std::string>>();
		std::unordered_set<std::string> materialGuids;
		for (const auto& guid : loaded.resourcePlan.materialGuids)
		{
			VansAssetGuid parsed;
			if (!VansAssetGuid::TryParse(guid, parsed) || !materialGuids.insert(guid).second)
				throw std::runtime_error("Invalid or duplicate packaged material GUID: " + guid);
		}
		std::unordered_set<std::string> passGuids, passIds, channels;
		const auto passes = resourcePlan.value("projectRenderPasses", Json::array());
		if (!passes.is_array() || passes.size() > 64)
		{
			error = "Packaged projectRenderPasses must contain at most 64 entries";
			return false;
		}
		for (const auto& pass : passes)
		{
			VansSceneResourceBuildPlan::ProjectRenderPass decoded;
			const auto text = pass.at("guid").get<std::string>();
			if (!VansAssetGuid::TryParse(text, decoded.guid) || !passGuids.insert(text).second ||
				!ReadRenderPassAsset(DecodeSerializedValueJson(pass.at("definition")), decoded.definition, error) ||
				!passIds.insert(decoded.definition.passId).second)
			{
				if (error.empty()) error = "Invalid or duplicate packaged project RenderPass";
				return false;
			}
			for (const auto& target : decoded.definition.targets)
				if (!target.exportChannel.empty() && !channels.insert(target.exportChannel).second)
				{
					error = "Duplicate packaged RenderPass export channel";
					return false;
				}
			loaded.resourcePlan.projectRenderPasses.push_back(std::move(decoded));
		}
		loaded.resourcePlan.includeDefaultTextureSet =
			resourcePlan.value("includeDefaultTextureSet", loaded.resourcePlan.includeDefaultTextureSet);
		loaded.resourcePlan.loadRegisteredShaders =
			resourcePlan.value("loadRegisteredShaders", loaded.resourcePlan.loadRegisteredShaders);

		for (const auto& mesh : resourcePlan.value("meshes", Json::array()))
			loaded.resourcePlan.meshes.push_back(DecodeMesh(mesh));
		for (const auto& texture : resourcePlan.value("textures", Json::array()))
			loaded.resourcePlan.textures.push_back(DecodeTexture(texture));
		for (const auto& shader : resourcePlan.value("shaders", Json::array()))
			loaded.resourcePlan.shaders.push_back(DecodeShader(shader));
		for (const auto& audio : resourcePlan.value("audios", Json::array()))
			loaded.resourcePlan.audios.push_back(DecodeAudio(audio));
		for (const auto& video : resourcePlan.value("videos", Json::array()))
			loaded.resourcePlan.videos.push_back(DecodeVideo(video));
		for (const auto& volume : resourcePlan.value("sparseVolumes", Json::array()))
		{
			const auto guid = volume.get<std::string>();
			loaded.resourcePlan.sparseVolumes.push_back({guid, guid, {}});
		}

		loaded.runtimeAssetBindings =
			root.value("runtimeAssetBindings", std::map<std::string, std::string>{});
		ContentPathKeys pathKeys;
		for (const auto& record : root.at("assetIndex"))
			loaded.assetIndex.push_back(DecodeAssetIndexRecord(record, contentMount, pathKeys));

		outPlan = std::move(loaded);
		return true;
	}
	catch (const std::exception& exception)
	{
		error = exception.what();
		return false;
	}
}

bool VansPackagedResourcePlanIO::PrepareRuntime(VansPackagedResourcePlan& plan,
    std::vector<VansAssetRecord>& records, std::string& error)
{
    const auto& mount = plan.contentMount;
    const auto root = mount.Root();
    std::vector<VansAssetRecord> candidate;
    std::unordered_map<std::string, std::size_t> byGuid;
    std::unordered_set<std::string> paths;
    try
    {
        for (const auto& item : plan.assetIndex)
        {
            VansAssetRecord record;
            if (!VansAssetGuid::TryParse(item.guid, record.guid) || record.guid.ToString() != item.guid ||
                !byGuid.emplace(item.guid, candidate.size()).second)
                throw std::runtime_error("Invalid or duplicate package GUID: " + item.guid);
            record.type = VansAssetDatabase::ParseSerializedType(item.type);
            if (record.type == VansAssetType::Unknown)
                throw std::runtime_error("Invalid asset type " + item.type + " for " + item.guid);
            record.state = item.missing ? VansAssetState::Missing : VansAssetState::Discovered;
            record.authoringPath = item.authoringPath;
            record.artifactPath = item.artifactPath;
            record.sourceHash = item.sourceHash;
            record.metaHash = item.metaHash;
            if (item.artifactFormat == "imported")
                record.artifactFormat = VansAssetArtifactFormat::Imported;
            else if (item.artifactFormat == "source")
            {
                record.artifactFormat = VansAssetArtifactFormat::Source;
                record.sourcePath = record.artifactPath;
            }
            else if (item.artifactFormat == "ui-cooked" && record.type == VansAssetType::UIXaml &&
                     record.artifactPath.extension() == ".fuib")
                record.artifactFormat = VansAssetArtifactFormat::Cooked;
            else if (item.artifactFormat == "gaf-cooked")
                record.artifactFormat = VansAssetArtifactFormat::Cooked;
            else if (item.artifactFormat != "none")
                throw std::runtime_error("Invalid artifactFormat for " + item.guid + ": " + item.artifactFormat);
            if ((record.artifactFormat == VansAssetArtifactFormat::None) != record.artifactPath.empty() ||
                (item.missing && !record.artifactPath.empty()) ||
                (!record.artifactPath.empty() && !paths.insert(item.artifactPath).second))
                throw std::runtime_error("Missing or conflicting artifactPath for " + item.guid);
            if (!record.artifactPath.empty())
            {
                const auto relative = record.artifactPath.lexically_relative(root);
                const bool directory = record.artifactFormat == VansAssetArtifactFormat::Source &&
                    record.type == VansAssetType::Texture && mount.ContainsDirectory(relative);
                if (!directory && !mount.ContainsPacked(relative))
                    throw std::runtime_error("Missing packaged artifact: " + item.artifactPath);
                if (record.artifactFormat == VansAssetArtifactFormat::Imported &&
                    !((record.type == VansAssetType::Model && relative.extension() == ".vmesh") ||
                      (record.type == VansAssetType::Audio && relative.extension() == ".flac") ||
                      (record.type == VansAssetType::Texture && relative.extension() == ".vtex")))
                    throw std::runtime_error("Invalid imported entry " + item.artifactPath);
            }
            if (!item.missing)
            {
                const fs::path path(item.metaPath);
                const auto entry = path.lexically_relative(root);
                VansReadFileLease file;
                VansFileReadSnapshot input;
                auto snapshot = std::make_shared<VansAssetMetaReadSnapshot>();
                std::string issue;
                if (!mount.ContainsPacked(entry) || mount.OpenRead(entry, file) ||
                    !VansAssetMetaStorage::Load(file, path, snapshot->meta, issue, &input) ||
                    snapshot->meta.guid != record.guid || input.fingerprint.contentHash != record.metaHash ||
                    !snapshot->meta.HasObjectSettings())
                    throw std::runtime_error("Invalid metadata for " + item.guid + " at " + item.metaPath + " " + issue);
                if (record.type == VansAssetType::Texture &&
                    !ReadTextureImportSettings(snapshot->meta, record.textureImport, issue))
                    throw std::runtime_error("Invalid packaged texture settings for " + item.guid + ": " + issue);
                snapshot->fingerprint = input.fingerprint;
                record.metaSnapshot = std::move(snapshot);
            }
            candidate.push_back(std::move(record));
        }
        const auto require = [&](const std::string& guid, VansAssetType type)
        {
            const auto it = byGuid.find(guid);
            if (it == byGuid.end() || candidate[it->second].type != type || candidate[it->second].artifactPath.empty())
                throw std::runtime_error("Missing or incompatible required package asset: " + guid);
        };
        for (const auto& entry : plan.resourcePlan.meshes) require(entry.assetGuid, VansAssetType::Model);
        for (auto& entry : plan.resourcePlan.textures)
        {
            require(entry.assetGuid, VansAssetType::Texture);
            entry.mips = candidate[byGuid.at(entry.assetGuid)].textureImport.mips;
        }
        for (const auto& entry : plan.resourcePlan.audios) require(entry.assetGuid, VansAssetType::Audio);
        for (const auto& entry : plan.resourcePlan.videos) require(entry.assetGuid, VansAssetType::Video);
        for (const auto& entry : plan.resourcePlan.sparseVolumes) require(entry.assetGuid, VansAssetType::SparseVolume);
        for (const auto& entry : plan.resourcePlan.shaders) require(entry.assetGuid, VansAssetType::Shader);
        for (const auto& guid : plan.resourcePlan.materialGuids) require(guid, VansAssetType::Material);
        for (const auto& binding : plan.runtimeAssetBindings) require(binding.second, VansAssetType::Model);
        records = std::move(candidate);
        plan.assetIndex = {};
        return true;
    }
    catch (const std::exception& ex)
    {
        error = ex.what();
        return false;
    }
}
}
