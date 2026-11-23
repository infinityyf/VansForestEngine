#include "VansRenderBounds.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
	glm::vec3 SafeAxis(const glm::vec3& v, const glm::vec3& fallback)
	{
		const float len = glm::length(v);
		return len > 1.0e-8f ? v / len : fallback;
	}

	glm::vec4 ClipRow(const glm::mat4& m, int row)
	{
		return glm::vec4(m[0][row], m[1][row], m[2][row], m[3][row]);
	}
}

VansGraphics::VansRenderBounds VansGraphics::MakeRenderBoundsFromLocalAABB(
	const glm::vec3& localMin,
	const glm::vec3& localMax,
	const glm::mat4& localToWorld)
{
	const glm::vec3 localCenter = (localMin + localMax) * 0.5f;
	const glm::vec3 localHalfExtent = (localMax - localMin) * 0.5f;
	if (glm::any(glm::lessThan(localHalfExtent, glm::vec3(0.0f))))
		return VansRenderBounds{};
	return MakeRenderBoundsFromLocalOBB(
		localCenter,
		{ glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f) },
		localHalfExtent,
		localToWorld);
}

VansGraphics::VansRenderBounds VansGraphics::MakeRenderBoundsFromLocalOBB(
	const glm::vec3& localCenter,
	const std::array<glm::vec3, 3>& localAxes,
	const glm::vec3& localHalfExtent,
	const glm::mat4& localToWorld)
{
	VansRenderBounds bounds;
	if (glm::any(glm::lessThan(localHalfExtent, glm::vec3(0.0f))))
		return bounds;

	const glm::vec3 worldCenter = glm::vec3(localToWorld * glm::vec4(localCenter, 1.0f));
	const glm::mat3 linear(localToWorld);
	const glm::vec3 basisX = linear * localAxes[0] * localHalfExtent.x;
	const glm::vec3 basisY = linear * localAxes[1] * localHalfExtent.y;
	const glm::vec3 basisZ = linear * localAxes[2] * localHalfExtent.z;

	bounds.obb.center = worldCenter;
	bounds.obb.axisX = SafeAxis(basisX, glm::vec3(1.0f, 0.0f, 0.0f));
	bounds.obb.axisY = SafeAxis(basisY, glm::vec3(0.0f, 1.0f, 0.0f));
	bounds.obb.axisZ = SafeAxis(basisZ, glm::vec3(0.0f, 0.0f, 1.0f));
	bounds.obb.halfExtent = glm::vec3(glm::length(basisX), glm::length(basisY), glm::length(basisZ));
	bounds.obb.valid = true;

	for (uint32_t corner = 0; corner < 8; ++corner)
	{
		const glm::vec3 world =
			worldCenter +
			((corner & 1u) ? basisX : -basisX) +
			((corner & 2u) ? basisY : -basisY) +
			((corner & 4u) ? basisZ : -basisZ);
		bounds.corners[corner] = world;
		bounds.aabb.min = glm::min(bounds.aabb.min, world);
		bounds.aabb.max = glm::max(bounds.aabb.max, world);
	}

	bounds.valid = bounds.obb.IsValid() && bounds.aabb.IsValid();
	return bounds;
}

bool VansGraphics::RenderBoundsChanged(
	const VansRenderBounds& a,
	const VansRenderBounds& b,
	float epsilon)
{
	if (a.IsValid() != b.IsValid())
		return true;
	if (!a.IsValid())
		return false;

	return RenderOBBChanged(a.obb, b.obb, epsilon);
}

bool VansGraphics::RenderOBBChanged(const VansRenderOBB& a, const VansRenderOBB& b, float epsilon)
{
	const glm::vec3 eps(epsilon);
	return glm::any(glm::greaterThan(glm::abs(a.center - b.center), eps)) ||
		glm::any(glm::greaterThan(glm::abs(a.axisX - b.axisX), eps)) ||
		glm::any(glm::greaterThan(glm::abs(a.axisY - b.axisY), eps)) ||
		glm::any(glm::greaterThan(glm::abs(a.axisZ - b.axisZ), eps)) ||
		glm::any(glm::greaterThan(glm::abs(a.halfExtent - b.halfExtent), eps));
}

bool VansGraphics::SameRenderQueryBounds(const VansRenderBounds& a, const VansRenderBounds& b)
{
	return a.valid == b.valid && a.obb.valid == b.obb.valid &&
		a.aabb.min == b.aabb.min && a.aabb.max == b.aabb.max &&
		a.obb.center == b.obb.center && a.obb.axisX == b.obb.axisX &&
		a.obb.axisY == b.obb.axisY && a.obb.axisZ == b.obb.axisZ &&
		a.obb.halfExtent == b.obb.halfExtent;
}

VansGraphics::VansRenderClipFrustum::VansRenderClipFrustum(const glm::mat4& worldToClip)
{
	const glm::vec4 row0 = ClipRow(worldToClip, 0);
	const glm::vec4 row1 = ClipRow(worldToClip, 1);
	const glm::vec4 row2 = ClipRow(worldToClip, 2);
	const glm::vec4 row3 = ClipRow(worldToClip, 3);
	m_Planes = {
		row3 + row0,
		row3 - row0,
		row3 + row1,
		row3 - row1,
		row3 + row2,
		row3 - row2
	};
}

bool VansGraphics::VansRenderClipFrustum::Intersects(const VansRenderBounds& bounds) const
{
	return !bounds.IsValid() || IntersectsOBB(bounds.obb);
}

bool VansGraphics::VansRenderClipFrustum::IntersectsOBB(const VansRenderOBB& obb) const
{
	for (const glm::vec4& plane : m_Planes)
	{
		const glm::vec3 normal(plane);
		const float distance = glm::dot(normal, obb.center) + plane.w;
		const float projectedExtent =
			std::abs(glm::dot(normal, obb.axisX)) * obb.halfExtent.x +
			std::abs(glm::dot(normal, obb.axisY)) * obb.halfExtent.y +
			std::abs(glm::dot(normal, obb.axisZ)) * obb.halfExtent.z;
		if (distance + projectedExtent < 0.0f)
			return false;
	}
	return true;
}

bool VansGraphics::VansRenderClipFrustum::IntersectsAABB(
	const glm::vec3& boundsMin,
	const glm::vec3& boundsMax) const
{
	if (glm::any(glm::greaterThan(boundsMin, boundsMax)))
		return true;

	const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
	const glm::vec3 halfExtent = (boundsMax - boundsMin) * 0.5f;
	for (const glm::vec4& plane : m_Planes)
	{
		const glm::vec3 normal(plane);
		const float distance = glm::dot(normal, center) + plane.w;
		const float projectedExtent = glm::dot(glm::abs(normal), halfExtent);
		if (distance + projectedExtent < 0.0f)
			return false;
	}
	return true;
}

VansGraphics::VansRenderClipFrustum::BoxRelation
VansGraphics::VansRenderClipFrustum::ClassifyAABB(const VansRenderAABB& bounds) const
{
	const glm::vec3 center = bounds.min * 0.5f + bounds.max * 0.5f;
	const glm::vec3 halfExtent = bounds.max * 0.5f - bounds.min * 0.5f;
	const glm::vec3 magnitude = glm::max(glm::abs(bounds.min), glm::abs(bounds.max));
	bool inside = true;
	for (const glm::vec4& plane : m_Planes)
	{
		const glm::vec3 normal(plane);
		const glm::vec3 absNormal = glm::abs(normal);
		const float distance = glm::dot(normal, center) + plane.w;
		const float projectedExtent = glm::dot(absNormal, halfExtent);
		// 包围盒合并及叶 OBB 的投影舍入都纳入边界余量。
		const float error = (32.0f * std::numeric_limits<float>::epsilon()) *
			(glm::dot(absNormal, magnitude) + std::abs(plane.w));
		if (distance + projectedExtent < -error)
			return BoxRelation::Outside;
		inside &= distance - projectedExtent > error;
	}
	return inside ? BoxRelation::Inside : BoxRelation::Intersecting;
}

bool VansGraphics::RenderBoundsIntersectsClipFrustum(const VansRenderBounds& bounds, const glm::mat4& worldToClip)
{
	return VansRenderClipFrustum(worldToClip).Intersects(bounds);
}

bool VansGraphics::RenderAABBIntersectsClipFrustum(
	const glm::vec3& boundsMin, const glm::vec3& boundsMax, const glm::mat4& worldToClip)
{
	return VansRenderClipFrustum(worldToClip).IntersectsAABB(boundsMin, boundsMax);
}

bool VansGraphics::ProjectRenderBoundsToScreen(
	const VansRenderBounds& bounds,
	const glm::mat4& view,
	const glm::mat4& projection,
	const glm::vec2& viewportSize,
	float nearPlane,
	VansProjectedBounds& projected)
{
	projected = {};
	if (!bounds.IsValid() || viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
		return false;

	glm::vec2 uvMin(1.0f);
	glm::vec2 uvMax(0.0f);
	float nearestDepth = std::numeric_limits<float>::max();
	bool hasProjectedCorner = false;

	for (const glm::vec3& corner : bounds.corners)
	{
		// 单次投影同时给覆盖证明提供有限值检查，避免调用方重算八个角点。
		for (int component = 0; component < 3; ++component)
			if (!std::isfinite(corner[component])) return false;
		const glm::vec4 viewPos = view * glm::vec4(corner, 1.0f);
		for (int component = 0; component < 4; ++component)
			if (!std::isfinite(viewPos[component])) return false;
		const float linearDepth = -viewPos.z;
		if (linearDepth <= std::max(nearPlane, 0.001f))
			return false;

		const glm::vec4 clip = projection * viewPos;
		for (int component = 0; component < 4; ++component)
			if (!std::isfinite(clip[component])) return false;
		if (clip.w <= 0.0001f)
			return false;

		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		const glm::vec2 uv(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
		uvMin = glm::min(uvMin, uv);
		uvMax = glm::max(uvMax, uv);
		nearestDepth = std::min(nearestDepth, linearDepth);
		hasProjectedCorner = true;
	}

	if (!hasProjectedCorner)
		return false;
	if (uvMax.x < 0.0f || uvMin.x > 1.0f || uvMax.y < 0.0f || uvMin.y > 1.0f)
		return false;

	projected.uvMin = glm::clamp(uvMin, glm::vec2(0.0f), glm::vec2(1.0f));
	projected.uvMax = glm::clamp(uvMax, glm::vec2(0.0f), glm::vec2(1.0f));
	projected.nearestLinearDepth = nearestDepth;
	projected.valid = projected.uvMax.x >= projected.uvMin.x && projected.uvMax.y >= projected.uvMin.y;
	return projected.valid;
}
