#pragma once

#include <string>
#include <vector>
namespace Vans { class VansTimelineEditService; struct VansTimelineAsset; }
bool TestTimelineCatalogAuthoring(Vans::VansTimelineEditService& edit, std::vector<Vans::VansTimelineAsset>* fixtures = nullptr);

bool TestTimelineRegistryContract();
bool TestTimelinePropertyTransformContract();
bool TestTimelineSerializationContract();
bool TestTimelineCompileEvaluateContract();
bool TestTimelineSessionContract();
bool TestTimelineSessionFailureTransactionContract();
bool TestTimelineStationaryContinuousContract();
bool TestTimelinePreAnimatedStackContract();
bool TestTimelineTimeContract();
bool TestTimelineEventContract();
bool TestTimelineSubTimelineContract();
bool TestTimelineGenericExtensionContract();
bool TestTimelinePointAndRangeContract();
bool TestTimelineExternalClockContract();
bool TestTimelineEditorInteractionContract();
bool TestEventDispatchMutationContract();
