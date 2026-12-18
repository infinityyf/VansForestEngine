#include "VansUpscalerTypes.h"
#include <iterator>

namespace VansGraphics
{
	namespace
	{
		constexpr const char* Backends[] = { "Off", "FSR", "DLSS" };
		constexpr const char* Qualities[] = { "NativeAA", "Quality", "Balanced", "Performance", "UltraPerformance" };

		template<typename T, size_t N>
		bool Parse(std::string_view value, T& result, const char* const (&names)[N])
		{
			for (size_t i = 0; i < N; ++i)
			{
				if (value != names[i]) continue;
				result = static_cast<T>(i);
				return true;
			}
			return false;
		}
	}

	const char* ToString(VansUpscalerBackend backend)
	{
		const auto index = static_cast<size_t>(backend);
		return index < std::size(Backends) ? Backends[index] : "Unknown";
	}

	const char* ToString(VansUpscaleQualityMode quality)
	{
		const auto index = static_cast<size_t>(quality);
		return index < std::size(Qualities) ? Qualities[index] : "Unknown";
	}

	bool ParseUpscalerBackend(std::string_view value, VansUpscalerBackend& backend)
	{
		return Parse(value, backend, Backends);
	}

	bool ParseUpscaleQuality(std::string_view value, VansUpscaleQualityMode& quality)
	{
		return Parse(value, quality, Qualities);
	}

	const char* ToString(VansUpscalerFallbackReason reason)
	{
		switch (reason)
		{
		case VansUpscalerFallbackReason::None: return "None";
		case VansUpscalerFallbackReason::NotCompiled: return "NotCompiled";
		case VansUpscalerFallbackReason::RuntimeUnavailable: return "RuntimeUnavailable";
		case VansUpscalerFallbackReason::UnsupportedDevice: return "UnsupportedDevice";
		case VansUpscalerFallbackReason::UnsupportedQuality: return "UnsupportedQuality";
		case VansUpscalerFallbackReason::DriverOutOfDate: return "DriverOutOfDate";
		case VansUpscalerFallbackReason::MissingRuntimeBinary: return "MissingRuntimeBinary";
		case VansUpscalerFallbackReason::RuntimeIntegrityRejected: return "RuntimeIntegrityRejected";
		case VansUpscalerFallbackReason::ContextCreationFailed: return "ContextCreationFailed";
		case VansUpscalerFallbackReason::DispatchFailed: return "DispatchFailed";
		default: return "Unknown";
		}
	}
}
