#pragma once

#include "VansAnimationLayer.h"

#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
	class VansAnimationController;

	struct VansLocalAnimatorDefinition
	{
		std::string id;
		std::string animatorGuid;
		std::string maskGuid;
		float weight = 1.0f;
		bool enabled = true;
		bool autoPlay = true;
	};

	struct VansLocalAnimatorSetup
	{
		VansLocalAnimatorDefinition definition;
		std::unique_ptr<VansAnimationController> controller;
		VansBoneMaskAsset mask;
	};

	// Node 拥有局部实例；主 Controller 只借用此合成输入，不转移骨架或输出所有权。
	// 局部实例只产生 TRS，外层遮罩是不能被内部图扩大的一次写入边界。
	class VansLocalAnimatorSet final
	{
	public:
		VansLocalAnimatorSet();
		~VansLocalAnimatorSet();
		static bool ValidateDefinitions(const std::vector<VansLocalAnimatorDefinition>& definitions, std::string& error);
		bool Configure(std::vector<VansLocalAnimatorSetup> setups,
			const Skeleton& skeleton, std::string& error);
		VansAnimationController* Find(const std::string& id) const;
		std::vector<VansLocalAnimatorDefinition> GetDefinitions() const;
		bool SetWeight(const std::string& id, float weight);
		bool SetEnabled(const std::string& id, bool enabled);
		bool Empty() const { return m_Instances.empty(); }
		std::uint64_t GetGeneration() const { return m_Generation; }
		bool MatchesSkeleton(const Skeleton& skeleton) const;
		void Advance(float deltaTime, const Skeleton& skeleton);
		bool Apply(std::vector<glm::mat4>& localTransforms,
			const Skeleton& skeleton, std::string& error) const;
		void SetHostPaused(bool paused) { m_HostPaused = paused; }
		void StartAutoplay();
		void Stop();

	private:
		struct Instance;
		std::vector<std::unique_ptr<Instance>> m_Instances;
		VansAnimationFrameVector<VansBoneTransform> m_BindPose{ std::pmr::get_default_resource() };
		bool m_HostPaused = false;
		std::uint64_t m_Generation = 1;
	};
}
