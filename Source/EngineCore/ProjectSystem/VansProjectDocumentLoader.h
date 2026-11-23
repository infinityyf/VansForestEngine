#pragma once

#include "VansProjectDocumentSnapshot.h"

#include <string>

namespace Vans
{
struct VansProjectConfig;

struct VansProjectDocumentLoadResult
{
	VansProjectDocumentSnapshot m_Documents;
	VansProjectDocumentFingerprints m_Fingerprints;
	bool m_RenderSettingsLoaded = false;
	std::string m_RenderSettingsError;
	bool m_NavigationSettingsLoaded = false;
	std::string m_NavigationSettingsError;
};

class VansProjectDocumentLoader final
{
  public:
	static VansProjectDocumentLoadResult Load(const std::string& projectRoot, const VansProjectConfig& config,
											  const std::string& engineRoot);
};
} // namespace Vans
