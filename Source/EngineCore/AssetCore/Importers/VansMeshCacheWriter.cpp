#include "VansMeshCacheWriter.h"

#include "VansMeshCacheFormat.h"
#include "VansMultiMeshSource.h"
#include "VansStaticMeshSource.h"
#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <system_error>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace
{
using namespace Vans::MeshCacheFormat;

bool MeshPayloadHash(const Vans::VansReadFileLease& file, std::uint64_t& hash)
{
    if (file.Size() <= sizeof(MeshCacheHeader))
        return false;
    std::array<char, 64 * 1024> buffer;
    hash = Vans::VANS_FNV1A64_OFFSET_BASIS;
    for (std::uint64_t pos = sizeof(MeshCacheHeader); pos < file.Size(); pos += buffer.size())
    {
        const auto length = std::min<std::uint64_t>(buffer.size(), file.Size() - pos);
        if (Vans::VansReadAt(file, pos, buffer.data(), length))
            return false;
        hash = Vans::ContinueMemoryFnv1a64(hash, buffer.data(), length);
    }
    return true;
}

template<typename T>
bool WritePod(std::ostream& out, const T& value)
{
	static_assert(std::is_trivially_copyable_v<T>);
	out.write(reinterpret_cast<const char*>(&value), sizeof(T));
	return out.good();
}

bool WriteString(std::ostream& out, const std::string& value)
{
	const uint32_t size = static_cast<uint32_t>(std::min<size_t>(value.size(), UINT32_MAX));
	if (!WritePod(out, size))
		return false;
	if (size > 0)
		out.write(value.data(), size);
	return out.good();
}

template<typename T>
bool WriteVector(std::ostream& out, const std::vector<T>& values)
{
	static_assert(std::is_trivially_copyable_v<T>);
	const uint64_t count = static_cast<uint64_t>(values.size());
	if (!WritePod(out, count))
		return false;
	if (!values.empty())
		out.write(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
	return out.good();
}

bool WriteMaterialInfo(std::ostream& out, const VansGraphics::FBXSubmeshMaterialInfo& info)
{
	return WriteString(out, info.materialName)
		&& WriteString(out, info.diffuseTexPath)
		&& WriteString(out, info.normalTexPath)
		&& WriteString(out, info.metallicTexPath)
		&& WriteString(out, info.roughnessTexPath)
		&& WriteString(out, info.aoTexPath)
		&& WriteString(out, info.opacityTexPath)
		&& WritePod(out, info.diffuseColor)
		&& WritePod(out, info.specularColor)
		&& WritePod(out, info.emissiveColor)
		&& WritePod(out, info.opacity)
		&& WritePod(out, info.metallic)
		&& WritePod(out, info.roughness)
		&& WritePod(out, info.specularFactor)
		&& WritePod(out, info.shininess)
		&& WritePod(out, info.reflectionFactor);
}


bool Report(std::string& error, std::string message)
{
    error = std::move(message);
    return false;
}
}

Vans::VansMeshCacheWriter::~VansMeshCacheWriter()
{
    if (m_Output.is_open())
        m_Output.close();
    if (!m_Temporary.empty())
    {
        std::error_code ignored;
        std::filesystem::remove(m_Temporary, ignored);
    }
}

bool Vans::VansMeshCacheWriter::Open(const std::filesystem::path& cache, const VansFileFingerprint& source,
    bool importTangent, bool multiMesh, float scale, std::size_t sections, std::string& error)
{
    if (!m_Temporary.empty() || cache.empty() || !sections || sections > UINT32_MAX ||
        (!multiMesh && sections != 1))
        return Report(error, "Mesh cache requires a path and a valid section count");
    std::error_code ioError;
    if (!cache.parent_path().empty())
        std::filesystem::create_directories(cache.parent_path(), ioError);
    if (ioError)
        return Report(error, ioError.message());

    static std::atomic<std::uint64_t> next{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temporary = cache.native() + L".m-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(stamp) + L"-" + std::to_wstring(next.fetch_add(1, std::memory_order_relaxed));
    const HANDLE reserved = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (reserved == INVALID_HANDLE_VALUE)
        return Report(error, "Could not reserve mesh cache output: " +
            std::error_code(static_cast<int>(GetLastError()), std::system_category()).message());
    CloseHandle(reserved);
    m_Temporary = temporary;
    m_Target = cache;
    m_Output.open(m_Temporary, std::ios::binary | std::ios::trunc);
    if (!m_Output)
        return Report(error, "Could not open the reserved mesh cache output");

    MeshCacheHeader header{};
    std::memcpy(header.magic, kMeshCacheMagic.data(), kMeshCacheMagic.size());
    header.flags = multiMesh ? kMeshCacheFlagMultiMesh : 0u;
    header.submeshCount = static_cast<std::uint32_t>(sections);
    header.importTangent = importTangent ? 1u : 0u;
    header.scaleFactor = scale;
    header.sourceSize = source.size;
    header.sourceHash = source.contentHash;
    if (!WritePod(m_Output, header))
        return Report(error, "Could not write the mesh cache header");
    m_Remaining = sections;
    m_MultiMesh = multiMesh;
    error.clear();
    return true;
}

bool Vans::VansMeshCacheWriter::Append(const VansMeshCacheSection& section, std::string& error)
{
    if (!m_Output || !m_Remaining)
        return Report(error, "Mesh cache has no remaining section");
    if (section.vertexCount <= 0 || section.indexCount < 3 || section.indexCount % 3 ||
        static_cast<std::size_t>(section.indexCount) != section.indices.size())
        return Report(error, "Mesh cache section has invalid triangle dimensions");
    MeshCacheChunkHeader chunk{};
    chunk.vertexCount = section.vertexCount;
    chunk.indexCount = section.indexCount;
    chunk.vertexDataSize = section.vertexDataSize;
    if (section.lodSkin && !section.lodSkin->vertices.empty())
        chunk.flags = kMeshChunkHasLodSkin;
    if (!WritePod(m_Output, chunk)
        || !WriteString(m_Output, section.materialName)
        || !WriteString(m_Output, section.nodeName)
        || !WriteString(m_Output, section.nodePath)
        || !WritePod(m_Output, section.nodeBindTransform)
        || !WriteVector(m_Output, section.packedVertices)
        || !WriteVector(m_Output, section.positionsAndNormals)
        || !WriteVector(m_Output, section.texCoords)
        || !WriteVector(m_Output, section.indices)
        || !WriteVector(m_Output, section.wind.bones)
        || !WriteVector(m_Output, section.wind.vertices)
        || !WritePod(m_Output, section.wind.maximumDisplacement))
        return Report(error, "Could not write mesh cache geometry");
    if (chunk.flags)
    {
        const auto& skin = *section.lodSkin;
        std::vector<VansGraphics::VansSkinInfluenceRow> rows;
        if (!VansGraphics::VansSkinInfluenceRow::Pack(skin.vertices,rows) ||
            !WritePod(m_Output, skin.paletteSignature) || !WritePod(m_Output, skin.boneCount) ||
            !WritePod(m_Output, skin.sourceSection) || !WriteVector(m_Output, rows))
            return Report(error, "Could not write mesh cache skin weights");
    }
    if (m_MultiMesh)
    {
        static const VansGraphics::FBXSubmeshMaterialInfo defaultMaterial;
        if (!WriteMaterialInfo(m_Output, section.material ? *section.material : defaultMaterial))
            return Report(error, "Could not write mesh cache material");
    }
    --m_Remaining;
    return true;
}

bool Vans::VansMeshCacheWriter::Commit(std::string& error)
{
    if (!m_Output.is_open() || m_Remaining)
        return Report(error, "Mesh cache sections were not completely written");
    m_Output.flush();
    std::uint64_t hash = 0;
    {
        VansReadFileLease input;
        if (!m_Output || VansOpenRead(m_Temporary, input) || !MeshPayloadHash(input, hash))
            return Report(error, "Could not verify mesh cache payload");
    }
    m_Output.seekp(offsetof(MeshCacheHeader, payloadHash));
    if (!WritePod(m_Output, hash))
        return Report(error, "Could not write mesh cache payload hash");
    m_Output.close();
    if (!m_Output)
        return Report(error, "Could not flush mesh cache");
    if (!MoveFileExW(m_Temporary.c_str(), m_Target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return Report(error, "Could not replace mesh cache: " +
            std::error_code(static_cast<int>(GetLastError()), std::system_category()).message());
    m_Temporary.clear();
    VANS_LOG("[MeshCache] Wrote " << m_Target.string());
    error.clear();
    return true;
}

static bool IsMeshCacheCurrent(const std::string& cachePath, const Vans::VansFileFingerprint& source,
    bool importTangent, bool multiMesh, float scale)
{
    Vans::VansReadFileLease file;
    MeshCacheHeader header{};
    std::uint64_t hash = 0;
    return !Vans::VansOpenRead(cachePath, file) &&
        !Vans::VansReadAt(file, 0, &header, sizeof(header)) &&
        MeshCacheHeaderMatches(header, source, importTangent, multiMesh, scale, false) &&
        MeshPayloadHash(file, hash) && header.payloadHash == hash;
}

Vans::VansMeshCacheBuildStatus Vans::BuildMeshCache(const std::string& sourcePath,
    bool importTangent, bool multiMesh, float scaleFactor, const VansSkeletalMeshImportSettings& skeletalImport,
    const std::string& cachePath, std::string& error, const VansFileFingerprint* verifiedSource, bool allowCook)
{
    error.clear();
    if (cachePath.empty())
    {
        error = "Mesh cache path is empty";
        return VansMeshCacheBuildStatus::Failed;
    }
    VansFileFingerprint sourceStamp;
    if (!ComputeFileFingerprint(sourcePath, sourceStamp, &error, verifiedSource))
        return VansMeshCacheBuildStatus::Failed;
    if (IsMeshCacheCurrent(cachePath, sourceStamp, importTangent, multiMesh, scaleFactor))
        return VansMeshCacheBuildStatus::Current;

    const auto missingCache = [&]()
    {
        error = "Missing or stale mesh cache in reuse-only mode: " + cachePath;
        return VansMeshCacheBuildStatus::Failed;
    };
    if (!allowCook && !multiMesh)
        return missingCache();
    VansMeshCacheWriter writer;
    const std::uint32_t stride = (importTangent ? 12u : 8u) * sizeof(std::uint16_t);
    if (multiMesh)
    {
        VansMultiMeshSource source;
        if (!source.Open(sourcePath, importTangent, scaleFactor, skeletalImport, true, error))
            return VansMeshCacheBuildStatus::Failed;
        if (!source.CanWriteStaticCache() || source.Animation().hasAnimation)
            return VansMeshCacheBuildStatus::NotEligible;
        if (!allowCook)
            return missingCache();
        if (!writer.Open(cachePath, sourceStamp, importTangent, true, scaleFactor, source.SectionCount(), error))
            return VansMeshCacheBuildStatus::Failed;
        for (std::size_t i = 0; i < source.SectionCount(); ++i)
        {
            VansModelSourceSection part;
            if (!source.ReadSection(i, part, error))
                return VansMeshCacheBuildStatus::Failed;
            const auto& data = part.geometry;
            const VansMeshCacheSection view{ data.vertexCount, static_cast<int>(data.indices.size()), stride,
                part.materialName, part.nodeName, part.nodePath, part.nodeBindTransform,
                data.packedVertices, data.positionsAndNormals, data.texCoords, data.indices,
                data.wind, &part.lodSkin, &part.material };
            if (!writer.Append(view, error))
                return VansMeshCacheBuildStatus::Failed;
        }
    }
    else
    {
        VansStaticMeshSource data;
        if (!ReadStaticMeshSource(sourcePath, importTangent, scaleFactor, data, error) ||
            !writer.Open(cachePath, sourceStamp, importTangent, false, scaleFactor, 1, error))
            return VansMeshCacheBuildStatus::Failed;
        const std::string empty;
        const glm::mat4 identity(1.0f);
        const VansMeshCacheSection view{ data.vertexCount, static_cast<int>(data.indices.size()), stride,
            empty, empty, empty, identity, data.packedVertices, data.positionsAndNormals,
            data.texCoords, data.indices, data.wind };
        if (!writer.Append(view, error))
            return VansMeshCacheBuildStatus::Failed;
    }
    return writer.Commit(error) ? VansMeshCacheBuildStatus::Cooked : VansMeshCacheBuildStatus::Failed;
}
