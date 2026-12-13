#include "VansAnimatorRuntimeCompiler.h"

#include "VansAnimationClipLoader.h"
#include "VansAnimatorValidator.h"

#include <unordered_map>

namespace VansGraphics
{
	std::unique_ptr<VansAnimationController> VansAnimatorRuntimeCompiler::Compile(
		const AnimatorAssetData& asset,
		const Skeleton& skeleton,
		const VansAnimatorClipResolver& clipResolver,
		const VansAnimatorMaskResolver& maskResolver,
		const VansAnimatorRuntimeCompileOptions& options,
		std::string& error)
	{
		error.clear();
		const bool localPoseOnly = options.mode == VansAnimatorRuntimeCompileMode::LocalPose;
		if (!VansAnimatorValidator::Validate(asset, error, localPoseOnly))
			return nullptr;
		const std::string rigGuid = options.animationRigGuidOverride.empty()
			? asset.animationRigGuid : options.animationRigGuidOverride;
		if (!options.rigResolver)
		{
			error = "Animator compilation requires an Animation Rig asset resolver";
			return nullptr;
		}
		const std::shared_ptr<const VansAnimationRigAsset> rigAsset =
			options.rigResolver(rigGuid, error);
		if (!rigAsset)
			return nullptr;
		VansAnimationRigAsset physicalRig;
		Skeleton physicalSkeleton;
		if (!VansAnimationRigCompiler::BuildRuntimeSkeleton(
			physicalRig, skeleton, physicalSkeleton, error))
			return nullptr;
		auto controller = std::make_unique<VansAnimationController>();
		controller->SetLocalPoseOnly(localPoseOnly);
		auto runtimeSkeleton = std::make_unique<Skeleton>();
		if (!VansAnimationRigCompiler::BuildRuntimeSkeleton(
			*rigAsset, physicalSkeleton, *runtimeSkeleton, error))
			return nullptr;
		controller->SetRuntimeSkeleton(std::move(runtimeSkeleton));
		const Skeleton& compiledSkeleton = *controller->GetRuntimeSkeleton();
		VansCompiledAnimationRig compiledRig;
		if (!VansAnimationRigCompiler::Compile(*rigAsset, compiledSkeleton, compiledRig, error))
		{
			error = "Animation Rig '" + rigGuid + "' failed compilation: " + error;
			return nullptr;
		}
		std::unordered_map<std::string, VansAnimationClip> clips;
		const bool compileFullGraph = options.mode != VansAnimatorRuntimeCompileMode::ExternalPoseTarget || asset.externalPoseTargetAllowsGraphSets;
		const bool composeSource=options.mode!=VansAnimatorRuntimeCompileMode::RetargetSource || asset.composeBeforeRetarget;
		if (compileFullGraph)
		{
			if (!clipResolver)
			{
				error = "Animator full-graph compilation requires a Clip asset resolver";
				return nullptr;
			}
			if (!VansAnimationClipLoader::LoadClipsFromRefs(
				asset.clipRefs, clipResolver, &physicalSkeleton, clips, error))
				return nullptr;
		}

		controller->SetName(asset.name);
		if (!controller->SetAnimationRig(
			std::move(compiledRig), options.queryProfileResolver, error))
			return nullptr;
		controller->SetAnimationRigAssetGuid(rigGuid);
		for (const AnimatorParameter& parameter : asset.parameters)
		{
			controller->AddParameter(parameter.name, parameter.type);
			switch (parameter.type)
			{
			case AnimatorParamType::Float: controller->SetFloat(parameter.name, parameter.floatVal); break;
			case AnimatorParamType::Bool: controller->SetBool(parameter.name, parameter.boolVal); break;
			case AnimatorParamType::Int: controller->SetInt(parameter.name, parameter.intVal); break;
			case AnimatorParamType::Trigger: break;
			case AnimatorParamType::Vector3: controller->SetVector3(parameter.name, parameter.vec3Val); break;
			case AnimatorParamType::Quaternion: controller->SetQuaternion(parameter.name, parameter.quatVal); break;
			}
		}
		for (auto& [name, clip] : clips)
			controller->AddClip(name, std::move(clip));

		if (compileFullGraph)
		{
			std::vector<VansAnimationLayerSetup> layers;
			layers.reserve(asset.layers.size());
			for (const VansAnimationLayerDefinition& definition : asset.layers)
			{
				VansAnimationLayerSetup setup;
				setup.definition = definition;
				if (definition.kind == VansAnimationLayerKind::Overlay)
				{
					if (!maskResolver)
					{
						error = "Animator full-graph compilation requires a Bone Mask asset resolver";
						return nullptr;
					}
					std::shared_ptr<const VansBoneMaskAsset> mask;
					if (!maskResolver(definition, mask, error))
						return nullptr;
					// An overlay with no mask asset is the generic full-body form.
					// Leave setup.mask empty; VansAnimationController expands it to
					// a full-body compiled mask for the target skeleton.
					if (mask)
						setup.mask = *mask;
				}
				layers.push_back(std::move(setup));
			}

			std::vector<VansAnimationGraphSetSetup> graphSets;
			graphSets.reserve(asset.graphSets.size());
			for (const VansAnimationGraphSetDefinition& definition : asset.graphSets)
			{
				VansAnimationGraphSetSetup graphSet;
				graphSet.definition = definition;
				if (!definition.characterMotionGraphId.empty())
					graphSet.characterMotionGraph = asset.FindGraph(definition.characterMotionGraphId)->Clone();
				graphSet.bindings.reserve(definition.bindings.size());
				for (const VansAnimationGraphBindingDefinition& bindingDefinition : definition.bindings)
				{
					VansAnimationGraphBindingSetup binding;
					binding.definition = bindingDefinition;
					if (bindingDefinition.enabled)
					{
						const VansAnimGraph* sourceGraph = asset.FindGraph(bindingDefinition.graphId);
						if (!sourceGraph)
						{
							error = "Graph Set '" + definition.name
								+ "' references a missing Graph";
							return nullptr;
						}
						binding.graph = sourceGraph->Clone();
						if (!binding.graph)
						{
							error = "Failed to instantiate Graph '" + bindingDefinition.graphId
								+ "' for Graph Set '" + definition.name + "'";
							return nullptr;
						}
					}
					graphSet.bindings.push_back(std::move(binding));
				}
				graphSets.push_back(std::move(graphSet));
			}

			if (!controller->SetAnimationGraphSets(
					std::move(layers), std::move(graphSets), asset.defaultGraphSetId,
					asset.defaultGraphSetTransition, asset.graphSetTransitionRules, error)
				|| !controller->SetSlots(asset.slots, error))
				return nullptr;
		}

		if (options.enableTargetPostProcess && composeSource)
		{
			if (const VansAnimGraph* sourcePostProcess = asset.FindTargetPostProcessGraph())
			{
				auto graph = sourcePostProcess->Clone();
				if (!graph)
				{
					error = "Failed to instantiate Target Post Process Graph";
					return nullptr;
				}
				if (!controller->SetTargetPostProcessGraph(std::move(graph), error))
					return nullptr;
			}
		}
		if (options.enableFinalComposition && composeSource)
		if (const VansAnimGraph* sourceComposition = asset.FindFinalCompositionGraph())
		{
			auto graph = sourceComposition->Clone();
			if (!graph)
			{
				error = "Failed to instantiate Final Composition Graph";
				return nullptr;
			}
			if (!controller->SetFinalCompositionGraph(std::move(graph), error, asset.finalCompositionAfterProcedural))
				return nullptr;
		}
		controller->EnableRootMotion(!localPoseOnly && options.enableRootMotion);
		if(!asset.externalPoseLayerGraphSetId.empty() && !controller->SetExternalPoseLayerGraphSet(asset.externalPoseLayerGraphSetId,error))return nullptr;
		controller->SetGraphRootMotionExtraction(!localPoseOnly && options.extractGraphRootMotion);
		controller->SetNormalizeRootPose(!localPoseOnly && options.normalizeRootPose.value_or(asset.normalizeRootPose));
		controller->EnableDebugMetrics(options.enableDebugMetrics);
		controller->Update(0.0f, compiledSkeleton);
		return controller;
	}
}
