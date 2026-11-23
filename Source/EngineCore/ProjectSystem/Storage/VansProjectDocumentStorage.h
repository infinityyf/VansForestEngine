#pragma once

#include "../VansProjectConfig.h"
#include "../VansProjectDocumentSnapshot.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace Vans
{
struct VansProjectDocumentSaveRequest;
struct VansProjectDocumentSaveResult;

class VansProjectDocumentStorage final
{
  public:
	static void RecordRead(VansProjectDocumentFingerprints& fingerprints,
		const std::filesystem::path& path, VansProjectDocumentDomain domain, VansFileReadSnapshot snapshot, bool decoded);
	static void RecordCreateTarget(VansProjectDocumentFingerprints& fingerprints,
		const std::filesystem::path& path, VansProjectDocumentDomain domain);
	static bool Save(const VansProjectDocumentSaveRequest& request, VansProjectDocumentSaveResult& result,
		std::string& error);
};

struct VansProjectDocumentSaveRequest
{
	std::string m_ProjectRootPath;
	VansProjectConfig m_Config;
	VansProjectDocumentSnapshot m_Documents;
	std::uint8_t m_DirtyMask = 0;
	VansProjectDocumentFingerprints m_ExpectedFingerprints;
};

struct VansProjectDocumentSaveResult
{
	VansProjectDocumentFingerprints m_Fingerprints;
};
} // namespace Vans
