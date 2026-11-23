#pragma once

#include "VansSceneDiagnostics.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

namespace Vans
{
struct VansSerializedValue;
struct VansPrefabSceneIndex;
struct VansSceneProjectContext;
class VansAssetObjectRepository;
class VansSceneDocument;

class VansValidatedSceneSnapshot
{
public:
	const VansSerializedValue& Root() const { return *m_Root; }
	const std::filesystem::path& SourcePath() const { return m_SourcePath; }
	bool IsCurrentFor(const VansSceneProjectContext& project) const;

private:
	friend class VansSceneRuntimeSnapshot;

	VansValidatedSceneSnapshot() = default;

	std::shared_ptr<const VansSerializedValue> m_Root;
	std::filesystem::path m_SourcePath;
	std::shared_ptr<const VansPrefabSceneIndex> m_PrefabIndex;
	const VansAssetObjectRepository* m_Repository = nullptr;
	std::uint64_t m_ProjectGeneration = 0;
};

// An immutable runtime load request. Only the document owner attaches validation and dependencies.
class VansSceneRuntimeSnapshot
{
public:
	static VansSceneRuntimeSnapshot FromResolved(VansSerializedValue root, std::filesystem::path sourcePath);
	std::optional<VansValidatedSceneSnapshot> ValidateForProject(
		const VansSceneProjectContext& project, SceneDiagnostics& diagnostics) const;
	bool Empty() const { return !m_Root || m_SourcePath.empty(); }

private:
	friend class VansSceneDocument;

	std::shared_ptr<const VansSerializedValue> m_Root;
	std::shared_ptr<const VansSerializedValue> m_AuthoringRoot;
	std::filesystem::path m_SourcePath;
	std::shared_ptr<const SceneDiagnostics> m_Diagnostics;
	std::shared_ptr<const VansPrefabSceneIndex> m_PrefabIndex;
	const VansAssetObjectRepository* m_Repository = nullptr;
	std::uint64_t m_ProjectGeneration = 0;
};
}

