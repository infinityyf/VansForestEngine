#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace VansRuntime
{
    namespace VansUIValues
    {
        inline std::string_view Trim(std::string_view text)
        {
            const auto begin = text.find_first_not_of(" \r\n\t");
            if (begin == text.npos) return {};
            return text.substr(begin, text.find_last_not_of(" \r\n\t") + 1 - begin);
        }

        inline bool Float(std::string_view text, float& result)
        {
            text = Trim(text);
            if (!text.empty() && text.front() == '+') text.remove_prefix(1);
            if (text.empty()) return false;
            float value = 0;
            const auto end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value)) return false;
            result = value;
            return true;
        }

        inline bool Color(std::string_view text, std::uint32_t& argb)
        {
            if (text == "White") argb = 0xffffffff;
            else if (text == "Black") argb = 0xff000000;
            else if (text == "Transparent") argb = 0x00ffffff;
            else
            {
                if ((text.size() != 7 && text.size() != 9) || text.front() != '#') return false;
                const auto end = text.data() + text.size();
                auto parsed = std::from_chars(text.data() + 1, end, argb, 16);
                if (parsed.ec != std::errc{} || parsed.ptr != end) return false;
                if (text.size() == 7) argb |= 0xff000000;
            }
            return true;
        }

        inline bool Extension(std::string_view value, std::string_view prefix, std::string_view& argument)
        {
            if (value.size() <= prefix.size() + 1 || value.substr(0, prefix.size()) != prefix ||
                value.back() != '}') return false;
            argument = Trim(value.substr(prefix.size(), value.size() - prefix.size() - 1));
            return !argument.empty() && argument.find_first_of("{}") == argument.npos;
        }

        inline unsigned Numbers(std::string_view value, float (&values)[4])
        {
            unsigned count = 0;
            while (count < 4)
            {
                const auto pos = value.find(',');
                if (!Float(value.substr(0, pos), values[count++])) return 0;
                if (pos == value.npos) return count;
                value.remove_prefix(pos + 1);
            }
            return 0;
        }
    }
}
