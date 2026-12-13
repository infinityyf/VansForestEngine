#pragma once

#include "../RuntimeCore/VansGenerationPool.h"
#include "../RuntimeCore/VansStableIdentity.h"

#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Vans
{
struct VansCameraViewIdTag;
struct VansCameraRigIdTag;
struct VansCameraShakeIdTag;
struct VansCameraContributionDomainIdTag;

using VansCameraViewId = VansStableId<VansCameraViewIdTag>;
using VansCameraRigId = VansStableId<VansCameraRigIdTag>;
using VansCameraShakeId = VansStableId<VansCameraShakeIdTag>;
using VansCameraContributionDomainId = VansStableId<VansCameraContributionDomainIdTag>;

struct VansCameraRigHandleTag;
struct VansCameraContributionHandleTag;
struct VansCameraShakeHandleTag;

struct VansCameraRigHandle
{
	VansGenerationHandle value;
	bool IsValid() const { return value.IsValid(); }
	explicit operator bool() const { return IsValid(); }
	friend bool operator==(VansCameraRigHandle left, VansCameraRigHandle right)
	{
		return left.value == right.value;
	}
	friend bool operator!=(VansCameraRigHandle left, VansCameraRigHandle right)
	{
		return !(left == right);
	}
};

struct VansCameraContributionHandle
{
	VansGenerationHandle value;
	bool IsValid() const { return value.IsValid(); }
	explicit operator bool() const { return IsValid(); }
	friend bool operator==(VansCameraContributionHandle left, VansCameraContributionHandle right)
	{
		return left.value == right.value;
	}
	friend bool operator!=(VansCameraContributionHandle left, VansCameraContributionHandle right)
	{
		return !(left == right);
	}
};

struct VansCameraShakeHandle
{
	VansGenerationHandle value;
	bool IsValid() const { return value.IsValid(); }
	explicit operator bool() const { return IsValid(); }
	friend bool operator==(VansCameraShakeHandle left, VansCameraShakeHandle right)
	{
		return left.value == right.value;
	}
	friend bool operator!=(VansCameraShakeHandle left, VansCameraShakeHandle right)
	{
		return !(left == right);
	}
};

enum VansCameraChannel : std::uint32_t
{
	VansCameraChannel_Position = 1u << 0u,
	VansCameraChannel_Rotation = 1u << 1u,
	VansCameraChannel_FieldOfView = 1u << 2u,
	VansCameraChannel_NearClip = 1u << 3u,
	VansCameraChannel_FarClip = 1u << 4u,
    VansCameraChannel_LookSource = 1u << 5u,
	VansCameraChannel_All = (1u << 6u) - 1u
};

struct VansCameraPose
{
	glm::vec3 position{ 0.0f };
	glm::vec3 rotationDegrees{ 0.0f };
};

// Camera rotations use pitch/yaw about the viewing direction, not object Euler axes.
glm::vec3 VansCameraForward(const glm::vec3& rotationDegrees);
glm::vec3 VansCameraUp(const glm::vec3& rotationDegrees);
glm::vec3 VansCameraLookRotation(const glm::vec3& direction, const glm::vec3& up,
	const glm::vec3& fallback = glm::vec3(0.0f));

struct VansCameraLens
{
	float fieldOfView = 45.0f;
	float nearClip = 0.1f;
	float farClip = 10000.0f;
};

struct VansCameraLensLimits
{
	float minimumFieldOfView = 1.0f;
	float maximumFieldOfView = 179.0f;
	float minimumNearClip = 0.1f;
	float minimumClipSeparation = 0.001f;
};

struct VansCameraLookSource
{
    std::uint64_t identity=0;
    float weight=1.0f;
};
struct VansCameraViewSnapshot
{
	VansCameraPose pose;
	VansCameraLens lens;
    std::vector<VansCameraLookSource> lookSources;
};

struct VansCameraProjectedPoint
{
	glm::vec3 viewport{ 0.0f };
	glm::vec2 screenDirection{ 0.0f };
	bool inFront = false;
	bool onScreen = false;
};

// 不读取 Transform；普通相机与最终仲裁视图复用同一投影和屏外方向约定。
bool VansProjectCameraPoint(const VansCameraViewSnapshot& view, float aspectRatio,
	const glm::vec3& worldPosition, VansCameraProjectedPoint& result);

bool VansValidateCameraLensLimits(
	const VansCameraLensLimits& limits,
	std::string& error);
bool VansValidateCameraView(
	const VansCameraViewSnapshot& view,
	const VansCameraLensLimits& limits,
	std::string& error);
bool VansClampCameraView(
	VansCameraViewSnapshot& view,
	const VansCameraLensLimits& limits,
	std::string& diagnostic);

enum class VansCameraFollowMode : std::uint8_t
{
	Fixed,
	SpringArm,
	Orbit,
	Rail
};

struct VansCameraFollowProfile
{
	bool enabled = false;
	VansCameraFollowMode mode = VansCameraFollowMode::Fixed;
	std::string targetBinding;
	glm::vec3 localOffset{ 0.0f };
	float positionDamping = 0.0f;
};

struct VansCameraLookAtProfile
{
	bool enabled = false;
	std::string targetBinding;
	glm::vec3 worldOffset{ 0.0f };
	float rotationDamping = 0.0f;
};

struct VansCameraCollisionProfile
{
	bool enabled = false;
	float radius = 0.2f;
	float minimumDistance = 0.1f;
	float padding = 0.05f;
	float recoverySeconds = 0.2f;
	std::vector<std::string> layers;
};

struct VansCameraCompositionProfile
{
	float screenX = 0.5f;
	float screenY = 0.5f;
	float deadZoneX = 0.1f;
	float deadZoneY = 0.1f;
};

struct VansCameraRigDefinition
{
	VansCameraRigId id;
	std::string stableName;
	VansCameraViewSnapshot initialView;
	VansCameraFollowProfile follow;
	VansCameraLookAtProfile lookAt;
	VansCameraCollisionProfile collision;
	float focusDistance = 10.0f;
	VansCameraCompositionProfile composition;
};

struct VansCameraBindingSnapshot
{
	VansCameraPose pose;
};

struct VansCameraCollisionQuery
{
	VansGenerationHandle bindingContext;
	glm::vec3 origin{ 0.0f };
	glm::vec3 desiredPosition{ 0.0f };
	float radius = 0.0f;
	std::vector<std::string> layers;
};

struct VansCameraCollisionResult
{
	bool blocked = false;
	float distance = 0.0f;
};

using VansCameraBindingResolver = std::function<bool(
	VansGenerationHandle, std::string_view, VansCameraBindingSnapshot&)>;
using VansCameraCollisionResolver = std::function<bool(
	const VansCameraCollisionQuery&, VansCameraCollisionResult&)>;

struct VansCameraShakeDefinition
{
	VansCameraShakeId id;
	std::string stableName;
	glm::vec3 translationAmplitude{ 0.0f };
	glm::vec3 rotationAmplitude{ 0.0f };
	float frequency = 12.0f;
	float attackSeconds = 0.05f;
	float sustainSeconds = 0.1f;
	float releaseSeconds = 0.15f;
	float minimumDistance = 0.0f;
	float maximumDistance = 25.0f;
	float falloffExponent = 1.0f;
	std::uint64_t seed = 0;
};

enum class VansCameraContributionKind : std::uint8_t
{
	Shot,
	Lens,
	PoseOffset,
	Shake,
	Impulse,
	LockOn,
	Custom
};

enum class VansCameraBlendMode : std::uint8_t
{
	Exclusive,
	Weighted,
	Additive
};

enum class VansCameraSpace : std::uint8_t
{
	World,
	CameraLocal
};

struct VansCameraContributionOwner
{
	VansCameraContributionDomainId domain;
	VansGenerationHandle writer;

	bool IsValid() const { return domain.IsValid() && writer.IsValid(); }
	friend bool operator==(const VansCameraContributionOwner& left,
		const VansCameraContributionOwner& right)
	{
		return left.domain == right.domain && left.writer == right.writer;
	}
	friend bool operator!=(const VansCameraContributionOwner& left,
		const VansCameraContributionOwner& right)
	{
		return !(left == right);
	}
};

struct VansCameraContributionSortKey
{
	std::int32_t layer = 0;
	std::int32_t hierarchicalBias = 0;
	std::int32_t priority = 0;
	std::uint64_t stableSequence = 0;
};

enum class VansCameraContributionLifetime : std::uint8_t
{
	Persistent,
	ResolveOnce
};

struct VansCameraContributionRequest
{
	VansCameraViewId view;
	VansCameraContributionOwner owner;
	VansCameraContributionKind kind = VansCameraContributionKind::Custom;
	VansCameraViewSnapshot value;
	VansCameraBlendMode blendMode = VansCameraBlendMode::Exclusive;
	VansCameraSpace space = VansCameraSpace::World;
	VansCameraContributionSortKey order;
	float weight = 1.0f;
	std::uint32_t channels = VansCameraChannel_All;
	bool enabled = true;
	VansCameraContributionLifetime lifetime = VansCameraContributionLifetime::Persistent;
	VansCameraShakeHandle shake;
	float shakeScale = 1.0f;
	std::uint64_t shakeSeed = 0;
	bool hasShakeOrigin = false;
	glm::vec3 shakeOrigin{ 0.0f };
	VansCameraRigHandle rig;
	VansGenerationHandle bindingContext;
	bool suppressUserLook = false;
};

struct VansResolvedCameraView
{
	VansCameraViewId view;
	VansCameraViewSnapshot snapshot;
	std::vector<VansCameraContributionHandle> appliedContributions;
    VansCameraContributionOwner exclusiveShotOwner;
};

class VansCameraRuntime
{
public:
	static VansCameraViewId MainView();
	bool SetLensLimits(VansCameraLensLimits limits, std::string& error);
	const VansCameraLensLimits& LensLimits() const { return m_LensLimits; }

	VansCameraRigHandle RegisterRig(VansCameraRigDefinition definition, std::string& error);
	bool UnregisterRig(VansCameraRigHandle rig);
	const VansCameraRigDefinition* ResolveRig(VansCameraRigHandle rig) const;
	const VansCameraRigDefinition* ResolveRig(VansCameraRigId rig) const;
	bool BindViewRig(VansCameraViewId view, VansCameraRigHandle rig, std::string& error,
		VansGenerationHandle bindingContext = {});
	bool SetBaseView(VansCameraViewId view, VansCameraViewSnapshot snapshot, std::string& error);
	void SetBindingResolver(VansCameraBindingResolver resolver)
	{
		m_BindingResolver = std::move(resolver);
	}
	void SetCollisionResolver(VansCameraCollisionResolver resolver)
	{
		m_CollisionResolver = std::move(resolver);
	}
	VansCameraShakeHandle RegisterShake(VansCameraShakeDefinition definition, std::string& error);
	bool UnregisterShake(VansCameraShakeHandle shake);
	const VansCameraShakeDefinition* ResolveShake(VansCameraShakeHandle shake) const;
	const VansCameraShakeDefinition* ResolveShake(VansCameraShakeId shake) const;
	void Advance(double deltaSeconds);

	VansCameraContributionHandle AddContribution(
		VansCameraContributionRequest request, std::string& error);
	VansCameraContributionHandle UpsertContribution(
		VansCameraContributionRequest request, std::string& error);
	bool UpdateContribution(
		VansCameraContributionHandle handle,
		VansCameraContributionRequest request,
		std::string& error);
	bool ReadContribution(
		VansCameraContributionHandle handle,
		VansCameraContributionRequest& outRequest) const;
	bool ReleaseContribution(VansCameraContributionHandle handle);
	bool ReleaseOwner(VansCameraContributionOwner owner);
	std::size_t ReleaseDomain(VansCameraContributionDomainId domain);
	void ClearContributions();
	void Clear();

	VansResolvedCameraView ResolveView(VansCameraViewId view,
		VansCameraContributionDomainId excludedDomain = {});
	VansResolvedCameraView ResolveAndConsumeView(VansCameraViewId view);
	bool IsUserLookSuppressed(VansCameraViewId view = {}) const;
	std::size_t ContributionCount() const { return m_Contributions.ActiveCount(); }

private:
	struct OwnerHash
	{
		std::size_t operator()(const VansCameraContributionOwner& owner) const noexcept;
	};
	struct ViewState
	{
		VansCameraRigHandle rig;
		VansGenerationHandle bindingContext;
		VansCameraViewSnapshot base;
		bool hasExplicitBase = false;
		VansCameraViewSnapshot solved;
		bool rigSolveInitialized = false;
		bool hasCollisionDistance = false;
		float collisionDistance = 0.0f;
	};
	struct ContributionState
	{
		VansCameraContributionRequest request;
		VansCameraViewSnapshot value;
		double shakeElapsedSeconds = 0.0;
		bool rigSolveInitialized = false;
		bool hasCollisionDistance = false;
		float collisionDistance = 0.0f;
	};
	struct ContributionSnapshot
	{
		VansCameraContributionHandle handle;
		VansCameraViewSnapshot value;
		VansCameraBlendMode blendMode = VansCameraBlendMode::Exclusive;
		VansCameraSpace space = VansCameraSpace::World;
		VansCameraContributionSortKey order;
		float weight = 1.0f;
		std::uint32_t channels = VansCameraChannel_All;
		bool enabled = true;
	};

	bool ClampView(VansCameraViewSnapshot& view, std::string_view source, std::string& error) const;
	bool ValidateContribution(VansCameraContributionRequest& request, std::string& error) const;
	std::vector<ContributionSnapshot> SnapshotContributions(VansCameraViewId view,
		VansCameraContributionDomainId excludedDomain = {}) const;
	void ReportResolvedClamp(VansCameraViewId view, const std::string& diagnostic);
	VansCameraViewSnapshot SolveRig(
		const VansCameraRigDefinition& definition,
		VansGenerationHandle bindingContext,
		VansCameraViewSnapshot previous,
		bool& initialized,
		bool& hasCollisionDistance,
		float& collisionDistance,
		double deltaSeconds);
	VansCameraViewSnapshot BaseFor(VansCameraViewId view) const;

	VansGenerationPool<VansCameraRigDefinition> m_Rigs;
	VansGenerationPool<ContributionState> m_Contributions;
	VansGenerationPool<VansCameraShakeDefinition> m_Shakes;
	std::unordered_map<VansCameraRigId, VansCameraRigHandle> m_RigIds;
	std::unordered_map<VansCameraShakeId, VansCameraShakeHandle> m_ShakeIds;
	std::unordered_map<VansCameraContributionOwner, VansCameraContributionHandle, OwnerHash> m_Owners;
	std::unordered_map<VansCameraViewId, ViewState> m_Views;
	std::unordered_map<VansCameraViewId, std::string> m_ReportedLensClamps;
	VansCameraBindingResolver m_BindingResolver;
	VansCameraCollisionResolver m_CollisionResolver;
	VansCameraLensLimits m_LensLimits;
	std::uint64_t m_NextSequence = 1;
};
}
