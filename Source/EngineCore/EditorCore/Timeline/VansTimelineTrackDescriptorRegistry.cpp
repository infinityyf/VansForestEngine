#include "VansTimelineTrackDescriptorRegistry.h"

namespace Vans
{
namespace
{
EditorAPI::AssetType AssetPicker(std::string_view kind)
{
	if (kind == "Audio") return EditorAPI::AssetType::Audio;
	if (kind == "Video") return EditorAPI::AssetType::Video;
	if (kind == "AnimationClip") return EditorAPI::AssetType::AnimationClip;
	if (kind == "Timeline") return EditorAPI::AssetType::Timeline;
	if (kind == "PostProcessProfile") return EditorAPI::AssetType::PostProcessProfile;
	if (kind == "Material") return EditorAPI::AssetType::Material;
	return EditorAPI::AssetType::Unknown;
}
}

std::vector<VansTimelineTrackDescriptor> VansTimelineTrackDescriptorRegistry::Build(
	const VansTimelineTrackExtensionRegistry& extensions)
{
	std::vector<VansTimelineTrackDescriptor> descriptors;
	for (const VansTimelineTrackExtensionDescriptor& extension : extensions.All())
	{
		VansTimelineTrackDescriptor descriptor;
		descriptor.typeId = extension.typeId;
		descriptor.stableName = extension.stableName;
		descriptor.displayName = extension.displayName;
		descriptor.category = extension.category;
		descriptor.binding = extension.binding;
		descriptor.supportsSections = VansHasTimelineFlag(extension.flags, VansTimelineTrackFlags::SupportsSections);
		descriptor.supportsChannels = VansHasTimelineFlag(extension.flags, VansTimelineTrackFlags::SupportsChannels);
		descriptor.pointOnly = VansHasTimelineFlag(extension.flags, VansTimelineTrackFlags::PointEdge) &&
			!VansHasTimelineFlag(extension.flags, VansTimelineTrackFlags::Continuous | VansTimelineTrackFlags::RangeEdge);
		descriptor.sectionAssetType = AssetPicker(extension.sectionAssetKind);
		descriptor.schema = &extension.sourceSchema;
		descriptors.push_back(std::move(descriptor));
	}
	return descriptors;
}

const VansTimelineTrackDescriptor* VansTimelineTrackDescriptorRegistry::Find(
	const std::vector<VansTimelineTrackDescriptor>& descriptors,
	VansTimelineTrackTypeId typeId)
{
	for (const auto& descriptor : descriptors) if (descriptor.typeId == typeId) return &descriptor;
	return nullptr;
}

const VansTimelineTrackDescriptor* VansTimelineTrackDescriptorRegistry::Find(
	const std::vector<VansTimelineTrackDescriptor>& descriptors,
	const VansTimelineTrackTypeRef& type)
{
	return Find(descriptors, type.typeId);
}
}
