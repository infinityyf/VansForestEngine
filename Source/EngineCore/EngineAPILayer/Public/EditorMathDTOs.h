#pragma once
#include <cmath>

namespace Vans::EditorAPI
{
	struct Vec2
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	struct Vec3
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
	};

	struct Vec4
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
		float w = 0.0f;
	};

    struct Quaternion
    {
        float x=0,y=0,z=0,w=1;
    };
    inline bool IsUnitQuaternion(const Quaternion& q)
    {
        const double length=double(q.x)*q.x+double(q.y)*q.y+double(q.z)*q.z+double(q.w)*q.w;
        return std::isfinite(length) && std::abs(length-1.0)<=1.0e-4;
    }
}
