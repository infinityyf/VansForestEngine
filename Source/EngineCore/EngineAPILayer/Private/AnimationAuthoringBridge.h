#pragma once

#include "../Public/EngineDTOs.h"

namespace Vans { struct VansSerializedValue; }

namespace Vans::EditorAPI
{

	class AnimationAuthoringBridge final
	{
	public:
		static AnimatorDocumentDecodeResult DecodeAnimator(const std::string& canonicalJson);
		static AnimatorDocumentEncodeResult EncodeAnimator(const AnimatorDocumentDTO& document);
		static BoneMaskDocumentDecodeResult DecodeBoneMask(const std::string& canonicalJson);
		static BoneMaskDocumentEncodeResult EncodeBoneMask(const VansBoneMaskDocumentDTO& document);
		static AnimationRigDocumentDecodeResult DecodeAnimationRig(const std::string& canonicalJson);
		static AnimationRigDocumentEncodeResult EncodeAnimationRig(const AnimationRigDocumentDTO& document);
		static BoneMaskCompileResult CompileBoneMask(
			const VansBoneMaskDocumentDTO& document,
			const AssetSkeletonSnapshot& skeleton);
		static bool EncodeNewAnimator(const std::string& name, const std::string& rigGuid,
			VansSerializedValue& source, std::string& error);
		static bool EncodeNewBoneMask(const std::string& name,
			VansSerializedValue& source, std::string& error);
	};
}
