#include "VansSplineIKSolver.h"
#include "../../VansPoseMath.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace VansGraphics
{
	namespace
	{
		constexpr float kEpsilon = 1.e-6f;
		constexpr std::size_t kMaxSamples = 1024;
		constexpr int kMaxDepth = 10;
		constexpr float kMinTurnCos = 0.996194698f; // 5 度。

		bool Finite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		bool Unit(glm::vec3& value)
		{
			const float length = glm::length(value);
			if (!Finite(value) || length <= kEpsilon) return false;
			value /= length;
			return true;
		}

		bool ProjectUp(glm::vec3& up, const glm::vec3& forward)
		{
			up -= forward * glm::dot(up, forward);
			return Unit(up);
		}

		glm::mat3 Frame(const glm::vec3& forward, const glm::vec3& up)
		{
			const glm::vec3 right = glm::normalize(glm::cross(up, forward));
			return glm::mat3(right, glm::cross(forward, right), forward);
		}

		float DistanceToSegment(const glm::vec3& point, const glm::vec3& a, const glm::vec3& b)
		{
			const glm::vec3 chord = b - a;
			const float square = glm::dot(chord, chord);
			const float t = square > kEpsilon * kEpsilon
				? std::clamp(glm::dot(point - a, chord) / square, 0.0f, 1.0f) : 0.0f;
			return glm::length(point - (a + t * chord));
		}

		bool SampleBezier(const glm::vec3& a, const glm::vec3& b,
			const glm::vec3& c, const glm::vec3& d, float tolerance, int depth,
			std::vector<VansSplineIKScratch::Sample>& samples, std::string& diagnostic)
		{
			glm::vec3 first = b - a, last = d - c, middle = c - b;
			if (!Unit(first) || !Unit(last))
			{ diagnostic = "Curve has a zero tangent/cusp"; return false; }
			const bool middleValid = Unit(middle);
			const bool flat = DistanceToSegment(b, a, d) <= tolerance
				&& DistanceToSegment(c, a, d) <= tolerance
				&& glm::dot(first, last) >= kMinTurnCos
				&& (!middleValid || (glm::dot(first, middle) >= kMinTurnCos
					&& glm::dot(middle, last) >= kMinTurnCos));
			if (flat)
			{
				if (samples.size() >= kMaxSamples)
				{ diagnostic = "Curve exceeded 1024 sampling points"; return false; }
				const float length = glm::length(d - samples.back().position);
				if (!std::isfinite(length) || length <= kEpsilon)
				{ diagnostic = "Curve contains coincident samples"; return false; }
				samples.push_back({ d, last, {}, samples.back().distance + length });
				return true;
			}
			if (depth == kMaxDepth)
			{ diagnostic = "Curve exceeded subdivision depth; relax curvature or tolerance"; return false; }
			const glm::vec3 ab = (a + b) * .5f, bc = (b + c) * .5f, cd = (c + d) * .5f;
			const glm::vec3 abc = (ab + bc) * .5f, bcd = (bc + cd) * .5f;
			const glm::vec3 center = (abc + bcd) * .5f;
			return SampleBezier(a, ab, abc, center, tolerance, depth + 1, samples, diagnostic)
				&& SampleBezier(center, bcd, cd, d, tolerance, depth + 1, samples, diagnostic);
		}

		// 双反射 RMF，只依赖当前路径；不使用上一帧或随机备用轴。
		bool TransportFrames(std::vector<VansSplineIKScratch::Sample>& samples, glm::vec3 up)
		{
			if (!ProjectUp(up, samples.front().tangent)) return false;
			samples.front().up = up;
			for (std::size_t i = 1; i < samples.size(); ++i)
			{
				const auto& previous = samples[i - 1];
				auto& current = samples[i];
				if (glm::dot(previous.tangent, current.tangent) < -0.9999f) return false;
				const glm::vec3 v1 = current.position - previous.position;
				const float square = glm::dot(v1, v1);
				if (square <= kEpsilon * kEpsilon) return false;
				glm::vec3 reflectedUp = previous.up - (2 * glm::dot(v1, previous.up) / square) * v1;
				const glm::vec3 reflectedTangent = previous.tangent - (2 * glm::dot(v1, previous.tangent) / square) * v1;
				const glm::vec3 v2 = current.tangent - reflectedTangent;
				const float square2 = glm::dot(v2, v2);
				if (square2 > kEpsilon * kEpsilon)
					reflectedUp -= (2 * glm::dot(v2, reflectedUp) / square2) * v2;
				if (!ProjectUp(reflectedUp, current.tangent)) return false;
				current.up = reflectedUp;
			}
			return true;
		}

		bool SphereHit(const glm::vec3& a, const glm::vec3& b, const glm::vec3& center,
			float radius, float minimum, float& result)
		{
			const glm::dvec3 direction = glm::dvec3(b) - glm::dvec3(a);
			const glm::dvec3 offset = glm::dvec3(a) - glm::dvec3(center);
			const double aa = glm::dot(direction, direction), bb = 2 * glm::dot(direction, offset);
			const double cc = glm::dot(offset, offset) - double(radius) * radius;
			if (aa <= 1.e-20) return false;
			double discriminant = bb * bb - 4 * aa * cc;
			const double tolerance = 1.e-12 * (bb * bb + std::abs(4 * aa * cc) + 1.e-20);
			if (discriminant < -tolerance) return false;
			discriminant = std::max(0.0, discriminant);
			const double q = -.5 * (bb + std::copysign(std::sqrt(discriminant), bb));
			double roots[2] = { q / aa, std::abs(q) > 1.e-20 ? cc / q : -bb / (2 * aa) };
			if (roots[0] > roots[1]) std::swap(roots[0], roots[1]);
			for (double root : roots)
				if (root >= double(minimum) - 1.e-7 && root <= 1.0 + 1.e-7)
				{ result = std::clamp(float(root), minimum, 1.0f); return true; }
			return false;
		}
	}

	void VansSplineIKScratch::Reserve(std::size_t skeletonBones)
	{
		samples.reserve(kMaxSamples);
		points.reserve(16);
		joints.reserve(VansMaxProceduralChainBones);
		jointUps.reserve(VansMaxProceduralChainBones);
		distances.reserve(VansMaxProceduralChainBones);
		rotations.reserve(VansMaxProceduralChainBones);
		stagedPose.reserve(skeletonBones);
		stagedModel.reserve(skeletonBones);
	}

	VansProceduralSolverResult VansSplineIKSolver::Solve(VansPoseWorkspace& pose,
		const VansCompiledSplineChain& chain, const std::vector<glm::vec3>& points,
		const VansSplineIKSettings& settings, VansSplineIKScratch& scratch, std::string& diagnostic)
	{
		VansProceduralSolverResult result;
		diagnostic.clear();
		const auto fail = [&](const std::string& message)
		{ diagnostic = message; return result; };
		if (!std::isfinite(settings.weight) || settings.weight < 0 || settings.weight > 1)
			return fail("Weight must be finite and in [0,1]");
		if (settings.weight == 0)
		{ result.status = VansProceduralSolverStatus::NoEffect; return result; }
		const std::size_t count = chain.boneIndices.size();
		if (count < 3 || count > VansMaxProceduralChainBones || chain.referenceUpLocal.size() + 1 != count
			|| points.size() < 2 || points.size() > 16 || !pose.GetSkeleton())
			return fail("Spline requires a compiled chain and 2-16 points including its root");
		if (!std::isfinite(settings.rollDegrees) || !std::isfinite(settings.startTwistDegrees)
			|| !std::isfinite(settings.endTwistDegrees) || !std::isfinite(settings.positionTolerance)
			|| settings.positionTolerance <= 0)
			return fail("Spline angles/tolerance must be finite; tolerance must be positive");
		for (int bone : chain.boneIndices)
			if (!pose.IsValidBone(bone)) return fail("Spline bone index is unavailable");
		// 只检查本次动态输入的支持条件，拓扑/身份归 Rig 编译器。
		for (int bone = chain.boneIndices.back(); bone >= 0;
			bone = pose.GetSkeleton()->bones[bone].parentIndex)
			if (glm::any(glm::greaterThan(glm::abs(pose.GetLocal(bone).scale - glm::vec3(1)), glm::vec3(1.e-5f))))
				return fail("Spline chain and its animated ancestors require unit bone scale");
		const int root = chain.boneIndices.front();
		if (glm::length(points.front() - pose.GetComponentPosition(root)) > settings.positionTolerance)
			return fail("Spline first point must be the input chain root");
		for (std::size_t i = 0; i < points.size(); ++i)
			if (!Finite(points[i]) || (i && glm::length(points[i] - points[i - 1]) <= kEpsilon))
				return fail("Control point " + std::to_string(i) + " is non-finite or coincident");

		auto& samples = scratch.samples;
		samples.clear();
		glm::vec3 firstTangent = points[1] - points[0];
		Unit(firstTangent);
		samples.push_back({ points[0], firstTangent, {}, 0 });
		for (std::size_t i = 0; i + 1 < points.size(); ++i)
		{
			const glm::vec3 m0 = i ? (points[i + 1] - points[i - 1]) * .5f : points[1] - points[0];
			const glm::vec3 m1 = i + 2 < points.size() ? (points[i + 2] - points[i]) * .5f : points.back() - points[i];
			if (!SampleBezier(points[i], points[i] + m0 / 3.0f,
				points[i + 1] - m1 / 3.0f, points[i + 1], settings.positionTolerance * .25f, 0, samples, diagnostic))
				return result;
		}
		const int parent = pose.GetSkeleton()->bones[root].parentIndex;
		const glm::quat parentRotation = parent >= 0 ? pose.GetComponentRotation(parent) : glm::quat(1, 0, 0, 0);
		if (!TransportFrames(samples, parentRotation * chain.rootUpAxisParentLocal))
			return fail("Root Up is parallel to the curve or the curve reference frame is degenerate");

		scratch.joints.resize(count); scratch.jointUps.resize(count); scratch.distances.resize(count);
		scratch.joints[0] = points[0]; scratch.jointUps[0] = samples[0].up; scratch.distances[0] = 0;
		std::size_t cursor = 0;
		float cursorT = 0;
		for (std::size_t i = 1; i < count; ++i)
		{
			const float length = glm::length(pose.GetLocal(chain.boneIndices[i]).translation);
			if (!std::isfinite(length) || length <= kEpsilon) return fail("Input bone segment has zero/non-finite length");
			bool found = false;
			for (; cursor + 1 < samples.size(); ++cursor, cursorT = 0)
			{
				const auto& a = samples[cursor]; const auto& b = samples[cursor + 1];
				float t;
				if (!SphereHit(a.position, b.position, scratch.joints[i - 1], length, cursorT, t)) continue;
				scratch.joints[i] = glm::mix(a.position, b.position, t);
				scratch.jointUps[i] = glm::mix(a.up, b.up, t);
				scratch.distances[i] = glm::mix(a.distance, b.distance, t);
				cursorT = t; found = true; break;
			}
			if (!found)
			{
				result.status = VansProceduralSolverStatus::Unreachable;
				result.limitReason = VansProceduralLimitReason::Reach;
				return fail("Segment " + std::to_string(i - 1) + ": no remaining bone-length intersection; extend the path or relax curvature");
			}
		}

		scratch.stagedPose = pose.GetLocalPose();
		scratch.rotations.resize(count - 1);
		glm::quat previousRotation = parentRotation;
		for (std::size_t i = 0; i + 1 < count; ++i)
		{
			glm::vec3 forward = scratch.joints[i + 1] - scratch.joints[i];
			glm::vec3 up = scratch.jointUps[i];
			glm::vec3 localForward = pose.GetLocal(chain.boneIndices[i + 1]).translation;
			glm::vec3 localUp = chain.referenceUpLocal[i];
			if (!Unit(forward) || !ProjectUp(up, forward) || !Unit(localForward) || !ProjectUp(localUp, localForward))
				return fail("Bone reference frame is degenerate at segment " + std::to_string(i));
			const float u = scratch.distances[i] / scratch.distances[count - 2];
			const float angle = settings.rollDegrees + glm::mix(settings.startTwistDegrees, settings.endTwistDegrees, u);
			const glm::quat target = glm::normalize(glm::angleAxis(glm::radians(angle), forward)
				* glm::quat_cast(Frame(forward, up) * glm::transpose(Frame(localForward, localUp))));
			const glm::quat local = glm::normalize(glm::inverse(previousRotation) * target);
			scratch.rotations[i] = local;
			scratch.stagedPose[chain.boneIndices[i]].rotation = local;
			previousRotation = target;
		}
		// 使用唯一通用层级传播验证满权重结果，不在求解器复制另一套 TRS 传播。
		if (!VansPoseMath::BuildModelTransforms(scratch.stagedPose, *pose.GetSkeleton(), scratch.stagedModel, &diagnostic)) return result;
		for (std::size_t i = 0; i < count; ++i)
		{
			const glm::vec3 actual = glm::vec3(scratch.stagedModel[chain.boneIndices[i]][3]);
			if (!Finite(actual) || glm::length(actual - scratch.joints[i]) > settings.positionTolerance)
				return fail("Reconstructed pose exceeded position tolerance at joint " + std::to_string(i));
			result.requestedPositionError = std::max(result.requestedPositionError,
				glm::length(pose.GetComponentPosition(chain.boneIndices[i]) - scratch.joints[i]));
		}
		for (int bone : chain.boneIndices) scratch.stagedPose[bone].rotation = pose.GetLocal(bone).rotation;
		for (std::size_t i = 0; i + 1 < count; ++i)
		{
			const int bone = chain.boneIndices[i];
			const glm::quat rotation = glm::normalize(glm::slerp(pose.GetLocal(bone).rotation, scratch.rotations[i], settings.weight));
			if (!pose.SetLocalRotation(bone, rotation))
			{
				for (std::size_t restore = 0; restore < i; ++restore)
					pose.SetLocalRotation(chain.boneIndices[restore], scratch.stagedPose[chain.boneIndices[restore]].rotation);
				return fail("Failed to commit a Spline bone rotation");
			}
		}
		for (std::size_t i = 0; i < count; ++i)
			result.effectivePositionError = std::max(result.effectivePositionError,
				glm::length(pose.GetComponentPosition(chain.boneIndices[i]) - scratch.joints[i]));
		result.status = VansProceduralSolverStatus::Solved;
		return result;
	}
}
