#pragma once

#include "EditorMathDTOs.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	enum class RuntimeTransformSpace : std::uint8_t
	{
		World,
		Local,
		Model
	};

	struct RuntimeTransformSnapshot
	{
		bool available = false;
		std::string entityGuid;
		RuntimeTransformSpace space = RuntimeTransformSpace::World;
		Vec3 position;
        Quaternion rotation;
		Vec3 scale = { 1.0f, 1.0f, 1.0f };
	};

	struct RuntimeTransformEdit
	{
		std::string entityGuid;
		RuntimeTransformSpace space = RuntimeTransformSpace::World;
		Vec3 position;
        Quaternion rotation;
		Vec3 scale = { 1.0f, 1.0f, 1.0f };
		bool writePosition = true;
		bool writeRotation = true;
		bool writeScale = true;
	};

	enum class RuntimeParentKind : std::uint8_t
	{
		None,
		Entity,
		Bone,
		Socket
	};

	struct RuntimeParentReference
	{
		RuntimeParentKind kind = RuntimeParentKind::None;
		std::string entityGuid;
		std::string animationComponentGuid;
		std::string anchorGuid;
		std::string poseCheckpoint;
	};

	enum class RuntimeReparentTransformPolicy : std::uint8_t
	{
		KeepWorld,
		KeepLocal,
		Snap
	};

}
