#pragma once

#include <nlohmann/json_fwd.hpp>

#include <string>

namespace Vans
{
class VansJsonDocumentCodec
{
public:
    using OrderedJson = nlohmann::ordered_json;
    using BasicJson = nlohmann::json;

    template<typename JsonT>
    static bool Emit(const JsonT& root, std::string& bytes, std::string& error);
    template<typename JsonT>
    static bool Parse(const std::string& bytes, JsonT& root, std::string& error);
};
}
