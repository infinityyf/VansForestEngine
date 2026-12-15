#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimatorRuntimeCompiler.h"
#include "../EngineCore/AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../EngineCore/AnimationCore/Storage/VansBoneMaskStorage.h"
#include "../EngineCore/AnimationCore/VansAnimationSampler.h"
#include "../EngineCore/AnimationCore/VansPoseMath.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
	using namespace VansGraphics;
	constexpr const char* kRigGuid = "871ac02a-331d-4876-9a14-70c274f81008";
	constexpr const char* kClipGuid = "be190732-31c7-4091-b33f-0da739657df5";
	void Require(bool condition, const std::string& message)
	{
		if (!condition) throw std::runtime_error(message);
	}

	Skeleton MakeSkeleton()
	{
		Skeleton skeleton;
		skeleton.sourceSkeletonGuid = "18cfb729-883b-4c50-bacf-5402ee5c08c2";
		for (int i = 0; i < 4; ++i)
		{
			BoneInfo bone;
			bone.id = i; bone.name = "joint" + std::to_string(i); bone.guid = bone.name;
			bone.canonicalPath = i == 0 ? bone.name : skeleton.bones.back().canonicalPath + "/" + bone.name;
			bone.parentIndex = i - 1;
			if (i < 3) bone.children = { i + 1 };
			skeleton.bones.push_back(std::move(bone));
			skeleton.topologicalOrder.push_back(i);
		}
		skeleton.RebuildIdentityMapsAndSignature();
		return skeleton;
	}

	std::unique_ptr<VansAnimationController> MakeController(const Skeleton& skeleton, bool local)
	{
		auto clip = std::make_shared<VansAnimationClipAsset>();
		clip->skeleton = skeleton;
		clip->clip.clipName = "motion"; clip->clip.duration = 2; clip->clip.ticksPerSecond = 60;
		clip->clip.boneKeyframes.resize(4);
		for (int bone = 0; bone < 4; ++bone)
			for (int frame = 0; frame <= 2; ++frame)
			{
				BoneKeyframe key{};
				key.time = static_cast<float>(frame);
				key.rotation = glm::quat(1, 0, 0, 0); key.scale = glm::vec3(1);
				// 故意携带全身键，验证局部实例不能越过外层遮罩。
				key.position = glm::vec3((local ? 10.0f : 1.0f) * (bone + 1) * frame, 0, 0);
				clip->clip.boneKeyframes[bone].push_back(key);
			}
		auto rig = std::make_shared<VansAnimationRigAsset>();
		rig->name = "test"; rig->skeletonGuid = skeleton.sourceSkeletonGuid;
		AnimatorAssetData asset;
		asset.name = "test"; asset.animationRigGuid = kRigGuid;
		asset.clipRefs.push_back({ "motion", kClipGuid, {} });
		AnimatorParameter parameter;
		parameter.name = "independent"; parameter.type = AnimatorParamType::Float;
		asset.parameters.push_back(parameter);
		AnimatorGraphAsset graph;
		graph.id = "pose"; graph.name = "Pose"; graph.graph = std::make_unique<VansAnimGraph>();
		auto player = std::make_unique<AnimGraphClipNode>();
		player->m_ClipName = "motion"; player->m_Loop = true;
		const int playerId = graph.graph->AddNode(std::move(player));
		const int outputId = graph.graph->AddNode(std::make_unique<AnimGraphOutputNode>());
		graph.graph->AddLink(playerId, 0, outputId, 0);
		asset.graphs.push_back(std::move(graph));
		VansAnimationLayerDefinition layer;
		layer.id = "base"; layer.name = "Base"; layer.kind = VansAnimationLayerKind::Base; layer.slotId = "default";
		asset.layers.push_back(layer);
		VansAnimationGraphSetDefinition graphSet;
		graphSet.id = "normal"; graphSet.name = "Normal"; graphSet.bindings.push_back({ "base", "pose", true });
		asset.graphSets.push_back(graphSet); asset.defaultGraphSetId = "normal";
		VansAnimationSlotDefinition slot;
		slot.id = "default"; slot.name = "Default"; slot.layerId = "base"; slot.group = "local";
		slot.defaultBlendIn = 0; slot.defaultBlendOut = 0; asset.slots.push_back(slot);
		VansAnimatorRuntimeCompileOptions options;
		options.mode = local ? VansAnimatorRuntimeCompileMode::LocalPose : VansAnimatorRuntimeCompileMode::FullGraph;
		options.normalizeRootPose = false;
		options.rigResolver = [rig](const auto&, auto&) { return rig; };
		std::string error;
		auto controller = VansAnimatorRuntimeCompiler::Compile(asset, skeleton,
			[clip](const auto&, auto& out, auto&) { out = clip; return true; },
			[](const auto&, auto& out, auto&) { out.reset(); return true; }, options, error);
		Require(controller != nullptr, error);
		return controller;
	}

	VansLocalAnimatorSetup MakeLocal(const Skeleton& skeleton, bool invalidMask = false)
	{
		VansLocalAnimatorSetup setup;
		setup.definition.id = "face"; setup.definition.animatorGuid = kRigGuid; setup.definition.maskGuid = "outer";
		setup.controller = MakeController(skeleton, true);
		setup.mask.id = "outer"; setup.mask.name = "Face"; setup.mask.defaultWeight = invalidMask ? 1.0f : 0.0f;
		VansBoneMaskBranchRule branch;
		branch.id = "face"; branch.rootBone = "joint2"; setup.mask.branchRules.push_back(branch);
		return setup;
	}

	void Tick(VansAnimationNode& node, float delta)
	{
		node.Update({ VansAnimationEvaluationPurpose::EditorPreview, delta });
	}

	void Run()
	{
		const auto skeleton = MakeSkeleton();
		VansAnimationNode node("local"), baseline("body");
		node.SetSkeleton(skeleton); baseline.SetSkeleton(skeleton);
		Require(node.SetController(MakeController(skeleton, false)), "host bind");
		Require(baseline.SetController(MakeController(skeleton, false)), "baseline bind");
		std::vector<VansLocalAnimatorSetup> setups;
		setups.push_back(MakeLocal(skeleton));
		std::string error;
		Require(node.ConfigureLocalAnimators(std::move(setups), error), error);
		auto* face = node.GetLocalAnimators().Find("face");
		Require(face && !node.GetLocalAnimators().Find("missing"), "local identity resolution");
		node.GetController()->Play(); baseline.GetController()->Play();
		for (int i = 0; i < 90; ++i)
		{
			Tick(node, 1.0f / 60); Tick(baseline, 1.0f / 60);
			for (int bone = 0; bone < 2; ++bone)
				Require((*node.GetFinalPoseView().localTransforms)[bone] ==
					(*baseline.GetFinalPoseView().localTransforms)[bone], "mask changed a body matrix");
		}
		Require((*node.GetFinalPoseView().localTransforms)[3][3].x >
			(*baseline.GetFinalPoseView().localTransforms)[3][3].x * 5, "face did not animate");
		face->SetFloat("independent", 5);
		Require(node.GetController()->GetFloat("independent") == 0, "parameter state leaked");
		const float faceTime = face->GetCurrentPlayTime();
		node.GetController()->SetSpeed(0.2f); Tick(node, 0.1f);
		Require(std::abs(face->GetCurrentPlayTime() - faceTime - 0.1f) < 1.e-5f, "body speed changed local clock");
		node.GetController()->Pause();
		const auto frozenBody = (*node.GetFinalPoseView().localTransforms)[1];
		const auto priorFace = (*node.GetFinalPoseView().localTransforms)[3]; Tick(node, 0.1f);
		Require((*node.GetFinalPoseView().localTransforms)[1] == frozenBody, "body advanced while paused");
		Require((*node.GetFinalPoseView().localTransforms)[3] != priorFace, "paused body blocked local playback");
		face->Pause();
		const auto frozenFace = (*node.GetFinalPoseView().localTransforms)[3];
		node.GetController()->Resume(); Tick(node, 0.1f);
		Require((*node.GetFinalPoseView().localTransforms)[3] == frozenFace, "body resumed a paused face");
		const float manuallyPausedTime = face->GetCurrentPlayTime();
		node.Pause(); Tick(node, .1f); node.Resume(); Tick(node, .1f);
		Require(face->GetPlaybackState() == AnimationState::Paused && face->GetCurrentPlayTime() == manuallyPausedTime,
			"host resume changed an independently paused local instance");
		face->Resume();
		VansSlotPlayRequest request;
		request.clipName = "motion"; request.externallyDriven = true; request.suppressRootMotion = true;
		const auto playback = face->PlaySlot("default", request);
		Require(static_cast<bool>(playback), "local slot play");
		Require(face->DriveSlot(playback, 0.25f, 1), "local slot seek"); Tick(node, 0.1f);
		Require(std::abs((*node.GetFinalPoseView().localTransforms)[3][3].x - 10.0f) < 1.e-4f,
			"externally driven face double advanced");
		const auto liveGeneration = node.GetLocalAnimators().GetGeneration();
		const float liveTime = face->GetCurrentPlayTime();
		setups.push_back(MakeLocal(skeleton));
		Require(node.ConfigureLocalAnimators(std::move(setups), error), error);
		face = node.GetLocalAnimators().Find("face");
		Require(face && node.GetLocalAnimators().GetGeneration() == liveGeneration &&
			face->GetFloat("independent") == 5 && face->GetCurrentPlayTime() == liveTime,
			"compatible local reload reset parameters, time or binding generation");
		Require(face->DriveSlot(playback, 0.5f, 1), "local reload invalidated a live Timeline slot handle");
		Tick(node, 0);
		Require(std::abs((*node.GetFinalPoseView().localTransforms)[3][3].x - 20.0f) < 1.e-4f,
			"reloaded local instance lost its externally driven slot");
		Require(face->StopSlot(playback, 0, true), "local slot release");
		const auto generation = node.GetLocalAnimators().GetGeneration();
		setups.push_back(MakeLocal(skeleton, true));
		Require(!node.ConfigureLocalAnimators(std::move(setups), error), "root/full-body mask accepted");
		Require(node.GetLocalAnimators().Find("face") == face &&
			node.GetLocalAnimators().GetGeneration() == generation, "failed configuration replaced live instance");
		const auto beforeReplaceTime = face->GetCurrentPlayTime();
		Require(node.SetController(MakeController(skeleton, false)), "host controller replacement");
		Require(node.GetLocalAnimators().Find("face") == face && face->GetCurrentPlayTime() == beforeReplaceTime,
			"body replacement reset face instance");
		node.GetController()->Play(); face->Stop(); Tick(node, 0.1f);
		Require(!face->GetLocalPoseOutput().valid, "stopped face retained a write");
		Require((*node.GetFinalPoseView().localTransforms)[3][3].x < 1, "face stop failed to restore body result");
		Require(!face->HasRootMotionDelta() && !face->IsRootMotionEnabled(), "local instance emitted root motion");
	}
}

bool RunLocalAnimatorContractTests()
{
	try { Run(); std::cout << "Local Animator contract passed\n"; return true; }
	catch (const std::exception& error) { std::cerr << "Local Animator: " << error.what() << '\n'; return false; }
}

bool RunOfficeMaleLocalAnimatorProjectContract(const std::string& projectRoot, const std::string& reportPath)
{
	try
	{
		using namespace VansGraphics;
		const std::filesystem::path project(projectRoot);
		const auto base = project / "Assets/Characters/OfficeMale";
		VansAnimationClip neutral;
		Skeleton skeleton;
		Require(VansAnimationClipIO::Load((base / "OfficeMale_ReferencePose.vclip").string(), neutral, skeleton), "project skeleton load");
		auto rig = std::make_shared<VansAnimationRigAsset>();
		std::string error;
		Require(VansAnimationRigStorage::Load(base / "OfficeMale.vanimrig", *rig, error), error);
		const auto compile = [&](const std::filesystem::path& path, bool local)
		{
			AnimatorAssetData asset;
			Require(VansAnimatorIO::Load(path.string(), asset), "Animator load: " + path.string());
			VansAnimatorRuntimeCompileOptions options;
			options.mode = local ? VansAnimatorRuntimeCompileMode::LocalPose : VansAnimatorRuntimeCompileMode::FullGraph;
			options.rigResolver = [rig](const auto&, auto&) { return rig; };
			auto result = VansAnimatorRuntimeCompiler::Compile(asset, skeleton,
				[&](const auto& ref, auto& out, auto& message)
				{
					auto clip = std::make_shared<VansAnimationClipAsset>();
					if (!VansAnimationClipIO::Load((project / ref.pathHint).string(), clip->clip, clip->skeleton))
					{ message = "Clip load: " + ref.pathHint; return false; }
					out = std::move(clip); return true;
				}, [](const auto&, auto& out, auto&) { out.reset(); return true; }, options, error);
			Require(result != nullptr, error);
			return result;
		};
		VansBoneMaskAsset mask;
		Require(VansBoneMaskStorage::Load(base / "Face/OfficeMale_Face.vbonemask", mask, error), error);
		const auto compiledMask = VansBoneMaskCompiler::Compile(mask, skeleton);
		Require(compiledMask.valid && compiledMask.activeBones.size() == 84 && skeleton.bones.size() == 236, "actual facial write domain changed");
		float maximumBodyDifference = 0, maximumFaceDifference = 0, bodyTravel = 0, facialMotion = 0;
		int evaluatedFrames = 0;
		for (int mode = 0; mode < 2; ++mode)
		{
			VansAnimationNode node("OfficeMale"), baseline("Body baseline");
			node.SetSkeleton(skeleton); baseline.SetSkeleton(skeleton);
			Require(node.SetController(compile(base / "OfficeMale.vanimator", false)), "body bind");
			Require(baseline.SetController(compile(base / "OfficeMale.vanimator", false)), "body baseline bind");
			VansLocalAnimatorSetup setup;
			setup.definition.id = "face"; setup.definition.maskGuid = mask.id;
			setup.controller = compile(base / "Face/OfficeMale_Face.vanimator", true); setup.mask = mask;
			std::vector<VansLocalAnimatorSetup> setups; setups.push_back(std::move(setup));
			Require(node.ConfigureLocalAnimators(std::move(setups), error), error);
			node.GetController()->Play(); baseline.GetController()->Play();
			if (mode == 1)
			{
				node.GetController()->SetFloat("RiseSpeed", 1);
				baseline.GetController()->SetFloat("RiseSpeed", 1);
			}
			auto* face = node.GetLocalAnimators().Find("face");
			const auto* rise = baseline.GetController()->GetClip("OfficeMale_SitToStand");
			Require(rise && rise->duration > 0, "office performance clip missing");
			const int pelvis = skeleton.FindBoneIndex("pelvis"), jaw = skeleton.FindBoneIndex("FACIAL_C_Jaw");
			Require(pelvis >= 0 && jaw >= 0, "office skeleton landmarks missing");
			// 首尾帧以角色片段为准，桌边路径调整后仍能检出时钟漂移或意外回绕。
			const auto endpoint = [&](float time)
			{
				VansAnimationSampleRequest sample;
				sample.previousTime = sample.currentTime = time; sample.loop = false; sample.extractRootMotion = false;
				VansPosePayload pose;
				Require(VansAnimationSampler::Sample(*rise, skeleton, sample, pose), "office endpoint sampling");
				return glm::vec3(VansPoseMath::Compose(pose.localPose[pelvis])[3]);
			};
			const auto seated = endpoint(0), standing = endpoint(rise->duration);
			Require(standing.y > seated.y + .2f && standing.x > seated.x + 1.f && standing.z > seated.z + 1.f,
				"office performance must rise and round the lamp end of the desk");
			VansSlotPlayRequest request;
			request.clipName = "Enzo"; request.externallyDriven = true; request.suppressRootMotion = true;
			request.blendIn = 0.0f; request.blendOut = 0.0f;
			const auto playback = face->PlaySlot("dialogue", request);
			Require(static_cast<bool>(playback), "actual face slot rejected");
			glm::mat4 initialBody(1), initialFace(1);
			for (int frame = 0; frame < 840; ++frame)
			{
				const float time = (frame * 1000 % 388800) / 60000.0f;
				Require(face->DriveSlot(playback, time, 1), "actual face Timeline seek");
				Tick(node, frame == 0 ? 0.0f : 1.0f / 60);
				Tick(baseline, frame == 0 ? 0.0f : 1.0f / 60);
				const auto view = node.GetFinalPoseView(), reference = baseline.GetFinalPoseView();
				Require(view.IsValid() && reference.IsValid(), "actual pose not published");
				VansAnimationSampleRequest sample;
				sample.previousTime = sample.currentTime = time; sample.loop = false; sample.extractRootMotion = false;
				VansPosePayload expected;
				Require(VansAnimationSampler::Sample(*face->GetClip("Enzo"), skeleton, sample, expected), "facial source sampling");
				for (std::size_t bone = 0; bone < skeleton.bones.size(); ++bone)
				{
					const bool facial = compiledMask.weights[bone] > 0;
					const auto expectedMatrix = facial ? VansPoseMath::Compose(expected.localPose[bone]) : (*reference.localTransforms)[bone];
					for (int column = 0; column < 4; ++column)
						for (int row = 0; row < 4; ++row)
						{
							const float difference = std::abs((*view.localTransforms)[bone][column][row] - expectedMatrix[column][row]);
							if (facial) maximumFaceDifference = std::max(maximumFaceDifference, difference);
							else maximumBodyDifference = std::max(maximumBodyDifference, difference);
						}
				}
				if (frame == 0) { initialBody = (*view.modelTransforms)[pelvis]; initialFace = (*view.localTransforms)[jaw]; }
				const auto hip = glm::vec3((*view.modelTransforms)[pelvis][3]);
				if (!mode || frame == 0)
					Require(glm::distance(hip, seated) < .001f, "seated first frame drifted");
				else if (frame / 60.0f > rise->duration + .1f)
					Require(glm::distance(hip, standing) < .001f, "standing pose did not hold");
				bodyTravel = std::max(bodyTravel, glm::distance(glm::vec3(initialBody[3]), glm::vec3((*view.modelTransforms)[pelvis][3])));
				for (int column = 0; column < 4; ++column)
					facialMotion = std::max(facialMotion, glm::length(initialFace[column] - (*view.localTransforms)[jaw][column]));
				++evaluatedFrames;
			}
		}
		Require(maximumBodyDifference == 0 && maximumFaceDifference < 1.e-5f && bodyTravel > .001f && facialMotion > .001f,
			"actual body/face composition mismatch: body=" + std::to_string(maximumBodyDifference) + " face=" + std::to_string(maximumFaceDifference));
		std::ofstream(reportPath) << nlohmann::json({{"status", "PASS"}, {"frames", evaluatedFrames},
			{"bodyModes", {"held seated frame", "one-shot rise and held standing frame"}}, {"skeletonBones", 236}, {"facialBones", 84},
			{"protectedBodyBones", 152}, {"maximumBodyLocalMatrixDifference", maximumBodyDifference},
			{"maximumFacialMatrixDifference", maximumFaceDifference}, {"bodyPelvisTravelMeters", bodyTravel},
			{"jawLocalMotion", facialMotion}}).dump(2);
		std::cout << "Actual OfficeMale body/face passed frames=" << evaluatedFrames << '\n';
		return true;
	}
	catch (const std::exception& error) { std::cerr << "OfficeMale Local Animator: " << error.what() << '\n'; return false; }
}
