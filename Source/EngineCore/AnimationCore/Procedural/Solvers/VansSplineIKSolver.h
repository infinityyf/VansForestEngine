#pragma once

#include "../VansPoseWorkspace.h"
#include "../VansAnimationRig.h"

namespace VansGraphics
{
	struct VansSplineIKSettings
	{
		float weight = 1.0f;
		float rollDegrees = 0.0f;
		float startTwistDegrees = 0.0f;
		float endTwistDegrees = 0.0f;
		float positionTolerance = 0.001f;
	};

	// 每个 Runtime 节点独占；不保存历史姿态或 Scene 引用。
	struct VansSplineIKScratch
	{
		struct Sample
		{
			glm::vec3 position, tangent, up;
			float distance = 0.0f;
		};
		std::vector<Sample> samples;
		std::vector<glm::vec3> points, joints, jointUps;
		std::vector<float> distances;
		std::vector<glm::quat> rotations;
		std::vector<VansBoneTransform> stagedPose;
		std::vector<glm::mat4> stagedModel;
		void Reserve(std::size_t skeletonBones);
	};

	class VansSplineIKSolver
	{
	public:
		static VansProceduralSolverResult Solve(
			VansPoseWorkspace& workspace,
			const VansCompiledSplineChain& chain,
			const std::vector<glm::vec3>& controlPointsModel,
			const VansSplineIKSettings& settings,
			VansSplineIKScratch& scratch,
			std::string& diagnostic);
	};
}
