#pragma once

namespace VansGraphics
{
	struct VansMotionMatchingOverlaySettings final
	{
		bool enabled = false;
		bool history = true;
		bool futureTrajectory = true;
		bool futureVelocities = false;
		bool actualVelocity = true;
		bool plannedVelocity = false;
		bool desiredVelocity = true;
		bool activeClipVelocity = true;
		bool selectedCandidateVelocity = false;
		bool appliedRootMotionVelocity = true;
		bool pivot = true;
		bool labels = true;
	};

	struct VansEditorDebugViewState final
	{
		bool wireframeMode = false;
		bool vehicleDebugGizmos = false;
		bool navigationPreviewGizmos = false;
		bool hiZCullDebugVisualization = false;
		bool skeletonDebugGizmos = false;
		bool skeletonDebugSelectedOnly = true;
		bool skeletonDebugShowNames = false;
		bool skeletonDebugShowRetargetSource = true;
		VansMotionMatchingOverlaySettings motionMatchingOverlay;
	};
}
