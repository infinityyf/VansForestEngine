#pragma once

#include "../../Util/VansFileFingerprint.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace Vans::MeshCacheFormat
{
	constexpr std::array<char, 8> kMeshCacheMagic = { 'F', 'R', 'E', 'M', 'E', 'S', 'H', '\0' };
	// Source content and import options determine reuse across authoring and deployed engine roots.
	constexpr uint32_t kMeshCacheFlagMultiMesh = 1u << 0;
	constexpr uint64_t kMeshCacheMaxVectorItems = 256ull * 1024ull * 1024ull;

	struct MeshCacheHeader
	{
		char magic[8] = {};
		uint32_t flags = 0;
		uint32_t submeshCount = 0;
		uint32_t importTangent = 0;
		float scaleFactor = 1.0f;
		uint64_t sourceSize = 0;
		uint64_t payloadHash = 0;
		uint64_t sourceHash = 0;
	};

	static_assert(sizeof(MeshCacheHeader) == 48);

	struct MeshCacheChunkHeader
	{
		int32_t vertexCount = 0;
		int32_t indexCount = 0;
		uint32_t vertexDataSize = 0;
		uint32_t flags = 0;
	};
	constexpr uint32_t kMeshChunkHasLodSkin = 1;

	static_assert(std::is_trivially_copyable_v<MeshCacheHeader>);
	static_assert(std::is_trivially_copyable_v<MeshCacheChunkHeader>);

	inline bool MeshCacheHeaderMatches(
		const MeshCacheHeader& header,
		const Vans::VansFileFingerprint& sourceStamp,
		bool importTangent,
		bool expectMultiMesh,
		float scaleFactor,
		bool trustCacheWithoutSource)
	{
		if (std::memcmp(header.magic, kMeshCacheMagic.data(), kMeshCacheMagic.size()) != 0)
			return false;
		if ((header.flags & ~kMeshCacheFlagMultiMesh) ||
            header.importTangent > 1 || !std::isfinite(header.scaleFactor))
			return false;
		if (((header.flags & kMeshCacheFlagMultiMesh) != 0) != expectMultiMesh)
			return false;
		if ((header.importTangent != 0) != importTangent)
			return false;
		if (std::abs(header.scaleFactor - scaleFactor) > 0.0001f)
			return false;
		if (trustCacheWithoutSource)
			return header.submeshCount > 0;
		return header.sourceSize == sourceStamp.size &&
			header.sourceHash == sourceStamp.contentHash &&
			header.submeshCount > 0;
	}

}
