#include "VansFileFingerprint.h"
#include "../IOCore/VansReadFile.h"

#include <algorithm>
#include <array>

namespace Vans
{
namespace
{
	constexpr std::uint64_t kFnvPrime = 1099511628211ull;

	void SetError(std::string* outError, const std::string& message)
	{
		if (outError)
			*outError = message;
	}
}

std::uint64_t ComputeMemoryFnv1a64(const void* data, std::size_t size)
{
	return ContinueMemoryFnv1a64(VANS_FNV1A64_OFFSET_BASIS, data, size);
}

std::uint64_t ContinueMemoryFnv1a64(std::uint64_t hash, const void* data, std::size_t size)
{
	const auto* bytes = static_cast<const unsigned char*>(data);
	for (std::size_t i = 0; i < size; ++i)
	{
		hash ^= static_cast<std::uint64_t>(bytes[i]);
		hash *= kFnvPrime;
	}
	return hash;
}

std::uint64_t ContinueUint64LittleEndianFnv1a64(std::uint64_t hash, std::uint64_t value)
{
	std::array<unsigned char, sizeof(value)> bytes{};
	for (std::size_t index = 0; index < bytes.size(); ++index)
		bytes[index] = static_cast<unsigned char>(value >> (index * 8));
	return ContinueMemoryFnv1a64(hash, bytes.data(), bytes.size());
}

bool ComputeFileFingerprint(
	const std::filesystem::path& path,
	VansFileFingerprint& outFingerprint,
	std::string* outError,
	const VansFileFingerprint* verified,
	bool* reused)
{
	if (reused)
		*reused = false;
	VansReadFileLease file;
	if (const auto openError = VansOpenRead(path, file))
	{
		SetError(outError, "Cannot open file for hashing: " + path.u8string() + " (" + openError.Message() + ")");
		return false;
	}

	const auto metadata = file.Metadata();
	// Without stable file identity and change time, validate the actual bytes.
	if (verified && metadata.inode != 0 && metadata.changedSeconds != 0 &&
		metadata == verified->metadata)
	{
		outFingerprint = *verified;
		if (reused)
			*reused = true;
		return true;
	}

	std::array<char, 64 * 1024> buffer;
	std::uint64_t hash = VANS_FNV1A64_OFFSET_BASIS;
	for (std::uint64_t offset = 0; offset < file.Size();)
	{
		const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), file.Size() - offset));
		if (const auto readError = VansReadAt(file, offset, buffer.data(), count))
		{
			SetError(outError, "Cannot read file for hashing: " + path.u8string() + " (" + readError.Message() + ")");
			return false;
		}
		hash = ContinueMemoryFnv1a64(hash, buffer.data(), count);
		offset += count;
	}

	VansReadFileLease current;
	if (VansOpenRead(path, current) || !(current.Metadata() == metadata))
	{
		SetError(outError, "File changed while hashing: " + path.u8string());
		return false;
	}
	outFingerprint = { metadata.size, FileWriteTimeTicks(metadata), hash, metadata };
	return true;
}

std::int64_t FileWriteTimeTicks(const VansReadFileMetadata& metadata)
{
#ifdef _WIN32
	// 保持现有 MSVC .vtex/.vmesh 缓存中自 1601 年起的 100 ns 时间刻度。
	constexpr std::int64_t windowsEpochOffset = 11644473600LL;
	return (metadata.modifiedSeconds + windowsEpochOffset) * 10000000LL + metadata.modifiedNanoseconds / 100;
#else
	// 非 Windows 主机的缓存时间戳使用 Unix 纳秒。
	return metadata.modifiedSeconds * 1000000000LL + metadata.modifiedNanoseconds;
#endif
}
}
