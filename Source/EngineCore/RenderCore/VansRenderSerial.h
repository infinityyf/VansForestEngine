#pragma once
#include <cstdint>

namespace VansGraphics
{
	template<typename Tag>
	class VansRenderSerial final
	{
	public:
		constexpr VansRenderSerial() = default;
		explicit constexpr VansRenderSerial(std::uint64_t value)
			: m_Value(value)
		{
		}

		constexpr std::uint64_t Value() const { return m_Value; }

		friend constexpr bool operator==(VansRenderSerial left, VansRenderSerial right)
		{
			return left.m_Value == right.m_Value;
		}

		friend constexpr bool operator!=(VansRenderSerial left, VansRenderSerial right)
		{
			return !(left == right);
		}

		friend constexpr bool operator<(VansRenderSerial left, VansRenderSerial right)
		{
			return left.m_Value < right.m_Value;
		}

	private:
		std::uint64_t m_Value = 0;
	};

	struct VansLogicFrameIdTag;
	struct VansRenderFrameIdTag;
	struct VansSurfaceEpochTag;
	struct VansRenderWorkSerialTag;

	using VansLogicFrameId = VansRenderSerial<VansLogicFrameIdTag>;
	using VansRenderFrameId = VansRenderSerial<VansRenderFrameIdTag>;
	using VansSurfaceEpoch = VansRenderSerial<VansSurfaceEpochTag>;

	using VansRenderWorkSerial = VansRenderSerial<VansRenderWorkSerialTag>;
}
