#include "VansAuthoringAssetCreationService.h"
#include "VansAssetDocumentRegistry.h"

#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AssetCore/Storage/VansAssetMetaStorage.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../AssetCore/Storage/VansJsonFileStorage.h"
#include "../SceneCore/VansAssetObjectBootstrapper.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace Vans
{
namespace
{
std::mutex g_BundlePublicationMutex;

std::wstring BundlePathKey(const std::filesystem::path& path)
{
	auto key = path.generic_wstring();
	std::transform(key.begin(), key.end(), key.begin(), std::towlower);
	return key;
}

bool IsInside(const std::filesystem::path& source, const std::filesystem::path& root)
{
	auto sourcePart = source.begin();
	for (const auto& parentPart : root)
	{
		if (sourcePart == source.end() || BundlePathKey(*sourcePart) != BundlePathKey(parentPart))
			return false;
		++sourcePart;
	}
	return sourcePart != source.end();
}

std::filesystem::path ResolveDirectory(const std::filesystem::path& directory,
	const std::filesystem::path& root)
{
	if (directory.empty() || root.empty())
		return {};
	const auto resolved = std::filesystem::weakly_canonical(directory);
	const auto allowedRoot = std::filesystem::weakly_canonical(root);
	if (BundlePathKey(resolved) == BundlePathKey(allowedRoot) || IsInside(resolved, allowedRoot))
		return resolved;
	return {};
}

bool SourcePathOccupied(const std::filesystem::path& path, const VansAssetDatabase& database)
{
	return std::filesystem::exists(path) ||
		std::filesystem::exists(VansAssetMeta::MetaPathFor(path)) ||
		database.Find(path) || VansAssetDocumentRegistry::Get().Find(path);
}

bool PrepareDirectory(const std::filesystem::path& directory, bool requireNew,
	std::vector<std::filesystem::path>& created, std::string& error)
{
	std::vector<std::filesystem::path> missing;
	for (auto path = directory; !path.empty(); path = path.parent_path())
	{
		std::error_code ec;
		if (std::filesystem::is_directory(path, ec))
		{
			if (path == directory && requireNew)
			{
				error = "The new asset folder already exists: " + path.u8string();
				return false;
			}
			break;
		}
		if (ec && ec != std::errc::no_such_file_or_directory)
		{
			error = "Cannot inspect asset directory '" + path.u8string() + "': " + ec.message();
			return false;
		}
		if (path == path.root_path())
		{
			error = "Cannot locate the asset directory root: " + path.u8string();
			return false;
		}
		missing.push_back(path);
	}
	for (auto entry = missing.rbegin(); entry != missing.rend(); ++entry)
	{
		std::error_code ec;
		const bool made = std::filesystem::create_directory(*entry, ec);
		if (ec || (!made && requireNew && *entry == directory))
		{
			error = "Cannot create asset directory '" + entry->u8string() + "': " +
				(ec ? ec.message() : "already exists");
			return false;
		}
		if (made)
			created.push_back(*entry);
	}
	return true;
}

VansAuthoringAssetCreationResult PublishBundle(
	VansAssetDatabase& database,
	VansAssetObjectRepository& repository,
	const std::filesystem::path& bundleDirectory,
	std::vector<VansAuthoringAssetCreateItem> items,
	std::string ioOperation,
	const VansAuthoringAssetCreationService::FinalizeCallback& finalize,
	bool requireNewDirectory)
{
	VansAuthoringAssetCreationResult result;
	VansStagedFileTransaction transaction;
	std::vector<std::filesystem::path> directories;
	std::vector<VansAssetObjectHandle<void>> objects;
	auto fail = [&](std::string message)
	{
		for (const auto object : objects)
			if (!repository.Remove(object.guid, object.generation))
				message += "\nObject changed during rollback: " + object.guid.ToString();
		for (const auto& record : result.records)
			if (!database.UndoNewRegistration(record))
				message += "\nAsset index changed during rollback: " + record.sourcePath.u8string();
		result.records.clear();
		if (transaction.Rollback(message))
		{
			// 只清理由本批 mkdir 创建的空目录。
			for (auto directory = directories.rbegin(); directory != directories.rend(); ++directory)
			{
				std::error_code ec;
				std::filesystem::remove(*directory, ec);
				if (ec && ec != std::errc::directory_not_empty)
					message += "\nCannot remove asset directory '" + directory->u8string() + "': " + ec.message();
			}
		}
		result.message = std::move(message);
		return std::move(result);
	};

	try
	{
		if (bundleDirectory.empty() || items.empty() || ioOperation.empty())
			return fail("Authoring asset bundle definition is incomplete.");

		std::unordered_set<std::wstring> uniquePaths;
		std::unordered_set<VansAssetGuid> uniqueGuids;
		for (auto& item : items)
		{
			const auto parent = std::filesystem::weakly_canonical(item.sourcePath.parent_path());
			item.sourcePath = (parent / item.sourcePath.filename()).lexically_normal();
			const auto metaPath = VansAssetMeta::MetaPathFor(item.sourcePath);
			if (!item.guid.IsValid() || item.type == VansAssetType::Unknown ||
				VansAssetDatabase::Classify(item.sourcePath) != item.type ||
				!IsInside(item.sourcePath, bundleDirectory) ||
				SourcePathOccupied(item.sourcePath, database) ||
				!uniquePaths.insert(BundlePathKey(item.sourcePath)).second ||
				!uniquePaths.insert(BundlePathKey(metaPath)).second ||
				!uniqueGuids.insert(item.guid).second || database.Find(item.guid))
				return fail("Asset bundle contains an invalid or occupied path or GUID: " + item.sourcePath.u8string());
            for(auto& sidecar:item.sidecars)
            {
                sidecar.first=std::filesystem::weakly_canonical(sidecar.first);
                if(!IsInside(sidecar.first,bundleDirectory) || SourcePathOccupied(sidecar.first,database) ||
                    !uniquePaths.insert(BundlePathKey(sidecar.first)).second)
                    return fail("Asset sidecar has an invalid or occupied path: "+sidecar.first.u8string());
            }
		}

		VansScopedIOContext io(VansIODomain::Authoring, std::move(ioOperation), true);
		std::string error;
		if (!PrepareDirectory(bundleDirectory, requireNewDirectory, directories, error))
			return fail(error);
		for (auto& item : items)
		{
            for(const auto& sidecar:item.sidecars)
            {
                if(!PrepareDirectory(sidecar.first.parent_path(),false,directories,error))return fail(error);
                VansStagedFile file;
                if(!VansFileStorage::StageWriteBytes(sidecar.first,sidecar.second,file,error))return fail(error);
                file.requireAbsent=true;transaction.Add(std::move(file));
            }
			if (!PrepareDirectory(item.sourcePath.parent_path(), false, directories, error))
				return fail(error);

			VansStagedFile file;
			const bool staged = item.payloadKind == VansAuthoringAssetPayloadKind::Bytes
				? VansFileStorage::StageWriteBytes(item.sourcePath, item.bytes, file, error)
				: VansJsonFileStorage::StageWrite(
					item.sourcePath,
					EncodeSerializedValueJson<nlohmann::ordered_json>(item.serializedRoot),
					file, error);
			if (!staged)
				return fail(error);
			file.requireAbsent = true;
			transaction.Add(std::move(file));

			VansAssetMeta meta;
			meta.guid = item.guid;
			meta.importer = VansAssetDatabase::ImporterFor(item.type);
			if (item.metaSettings)
				meta.SetSerializedSettings(std::move(*item.metaSettings));
			if (!VansAssetMetaStorage::StageSave(VansAssetMeta::MetaPathFor(item.sourcePath), meta, file, error))
				return fail(error);
			file.requireAbsent = true;
			transaction.Add(std::move(file));
		}
		if (!transaction.PreparePublish(error))
			return fail(error);

		result.records.reserve(items.size());
		for (const auto& item : items)
		{
			VansAssetRecord record;
			if (!database.RegisterNew(item.sourcePath, item.guid, record, error))
				return fail(error);
			result.records.push_back(std::move(record));
		}

		VansAssetObjectRepository candidates;
		const bool needsResourceIndex = std::any_of(result.records.begin(), result.records.end(),
			[](const auto& record) {
				return record.type == VansAssetType::Terrain || record.type == VansAssetType::PcgMask;
			});
		const auto resources = needsResourceIndex ? database.All() : std::vector<VansAssetRecord>{};
		const auto decoded = VansAssetObjectBootstrapper::Publish(
			result.records, candidates, resources, {}, &repository);
		if (!decoded)
			return fail(decoded.errors.front());
		if (!repository.AdoptNewObjects(candidates, objects, error))
			return fail(error);
		if (finalize && !finalize(error))
			return fail(error.empty() ? "Created authoring assets could not be finalized." : error);

		transaction.Commit();
		result.success = true;
		return result;
	}
	catch (const std::exception& exception)
	{
		return fail(exception.what());
	}
}
}

VansAuthoringAssetCreationResult VansAuthoringAssetCreationService::CreateNamed(
	VansAssetDatabase& database, VansAssetObjectRepository& repository,
	const VansNamedAuthoringAsset& request, const EncodeSource& encode)
{
	const std::lock_guard<std::mutex> publicationLock(g_BundlePublicationMutex);
	try
	{
		const auto directory = ResolveDirectory(request.directory, request.allowedRoot);
		if (directory.empty() || !std::filesystem::is_directory(directory))
			return {false, "Choose an existing asset folder inside the current project.", {}};

		const auto* descriptor = VansAssetDatabase::Describe(request.type);
		if (!descriptor || descriptor->canonicalExtension.empty())
			return {false, "Asset type has no canonical extension.", {}};
		const auto namePath = std::filesystem::u8path(request.name);
		if (namePath.empty() || namePath.filename() != namePath || namePath == "." || namePath == ".." ||
			request.name.find_first_of("<>:\"/\\|?*") != std::string::npos ||
			std::any_of(request.name.begin(), request.name.end(),
				[](unsigned char character) { return character < 32; }))
			return {false, "Asset name must be a non-empty file name.", {}};

		const int candidates = request.numberConflicts ? 1000 : 1;
		for (int index = 0; index < candidates; ++index)
		{
			const std::string suffix = index == 0 ? "" : " " + std::to_string(index);
			const auto source = directory / std::filesystem::u8path(
				request.name + suffix + std::string(descriptor->canonicalExtension));
			if (SourcePathOccupied(source, database))
				continue;

			VansAuthoringAssetCreateItem item;
			item.sourcePath = source;
			item.guid = VansAssetGuid::New();
			item.type = request.type;
			std::string error;
			if (!encode(source, item.guid, item.serializedRoot, error))
				return {false, std::move(error), {}};
			std::vector<VansAuthoringAssetCreateItem> items;
			items.push_back(std::move(item));
			return PublishBundle(database, repository, directory, std::move(items),
				"Authoring.CreateAsset", {}, false);
		}
		return {false, request.numberConflicts
			? "No unused asset filename is available."
			: "The requested asset filename is occupied.", {}};
	}
	catch (const std::exception& exception)
	{
		return {false, exception.what(), {}};
	}
}

VansAuthoringAssetCreationResult VansAuthoringAssetCreationService::CreateBundle(
	VansAssetDatabase& database,
	VansAssetObjectRepository& repository,
	std::filesystem::path bundleDirectory,
	std::vector<VansAuthoringAssetCreateItem> items,
	std::string ioOperation,
	FinalizeCallback finalize,
	bool requireNewDirectory)
{
	// Keep name selection, disk publication, and index updates ordered across create commands.
	const std::lock_guard<std::mutex> publicationLock(g_BundlePublicationMutex);
	try
	{
		const auto directory = ResolveDirectory(bundleDirectory, database.AssetsRoot());
		if (directory.empty())
			return {false, "Authoring asset folder must be inside project Assets.", {}};
		return PublishBundle(database, repository, directory, std::move(items),
			std::move(ioOperation), finalize, requireNewDirectory);
	}
	catch (const std::exception& exception)
	{
		return {false, exception.what(), {}};
	}
}
}
