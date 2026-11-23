#pragma once

#include "../Util/VansCommonUtils.h"

#include <array>
#include <cstdint>
#include <limits>

namespace VansGraphics
{
	struct VansRenderOBB
	{
		glm::vec3 center = glm::vec3(0.0f);
		glm::vec3 axisX = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 axisY = glm::vec3(0.0f, 1.0f, 0.0f);
		glm::vec3 axisZ = glm::vec3(0.0f, 0.0f, 1.0f);
		glm::vec3 halfExtent = glm::vec3(0.0f);
		bool valid = false;

		bool IsValid() const { return valid && glm::all(glm::greaterThanEqual(halfExtent, glm::vec3(0.0f))); }
	};

	struct VansProjectedBounds
	{
		glm::vec2 uvMin = glm::vec2(0.0f);
		glm::vec2 uvMax = glm::vec2(0.0f);
		float nearestLinearDepth = 0.0f;
		bool valid = false;
	};

	struct VansRenderAABB
	{
		glm::vec3 min = glm::vec3((std::numeric_limits<float>::max)());
		glm::vec3 max = glm::vec3(-(std::numeric_limits<float>::max)());

		bool IsValid() const
		{
			return min.x <= max.x && min.y <= max.y && min.z <= max.z;
		}
	};

	struct VansRenderBounds
	{
		VansRenderOBB obb;
		VansRenderAABB aabb;
		std::array<glm::vec3, 8> corners{};
		bool valid = false;

		bool IsValid() const { return valid && obb.IsValid() && aabb.IsValid(); }
	};

	class VansRenderClipFrustum
	{
	public:
		explicit VansRenderClipFrustum(const glm::mat4& worldToClip);
		bool Intersects(const VansRenderBounds& bounds) const;
		// 调用方已验证包围盒。
		bool IntersectsOBB(const VansRenderOBB& obb) const;
		bool IntersectsAABB(const glm::vec3& boundsMin, const glm::vec3& boundsMax) const;
		enum class BoxRelation { Outside, Intersecting, Inside };
		BoxRelation ClassifyAABB(const VansRenderAABB& bounds) const;

	private:
		std::array<glm::vec4, 6> m_Planes;
	};

	VansRenderBounds MakeRenderBoundsFromLocalAABB(
		const glm::vec3& localMin,
		const glm::vec3& localMax,
		const glm::mat4& localToWorld);

	VansRenderBounds MakeRenderBoundsFromLocalOBB(
		const glm::vec3& localCenter,
		const std::array<glm::vec3, 3>& localAxes,
		const glm::vec3& localHalfExtent,
		const glm::mat4& localToWorld);

	bool RenderBoundsChanged(
		const VansRenderBounds& a,
		const VansRenderBounds& b,
		float epsilon = 1.0e-4f);
	bool RenderOBBChanged(const VansRenderOBB& a, const VansRenderOBB& b, float epsilon);
	bool SameRenderQueryBounds(const VansRenderBounds& a, const VansRenderBounds& b);

	bool RenderBoundsIntersectsClipFrustum(
		const VansRenderBounds& bounds,
		const glm::mat4& worldToClip);

	// 轴对齐包围盒的轻量视锥测试；适用于地形 patch 等大量规则实例。
	bool RenderAABBIntersectsClipFrustum(
		const glm::vec3& boundsMin,
		const glm::vec3& boundsMax,
		const glm::mat4& worldToClip);

	bool ProjectRenderBoundsToScreen(
		const VansRenderBounds& bounds,
		const glm::mat4& view,
		const glm::mat4& projection,
		const glm::vec2& viewportSize,
		float nearPlane,
		VansProjectedBounds& projected);
}
