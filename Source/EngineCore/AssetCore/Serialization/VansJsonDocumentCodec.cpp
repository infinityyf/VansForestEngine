#include "VansJsonDocumentCodec.h"

#include <nlohmann/json.hpp>

#include <exception>

namespace Vans
{
template<typename JsonT>
bool VansJsonDocumentCodec::Emit(const JsonT& root, std::string& bytes, std::string& error)
{
    bytes.clear();
    error.clear();
    try
    {
        bytes = root.dump(4);
        bytes.push_back('\n');
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

template<typename JsonT>
bool VansJsonDocumentCodec::Parse(const std::string& bytes, JsonT& root, std::string& error)
{
    root = JsonT();
    error.clear();
    try
    {
        root = JsonT::parse(bytes);
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

template bool VansJsonDocumentCodec::Emit(const nlohmann::json&, std::string&, std::string&);
template bool VansJsonDocumentCodec::Emit(const nlohmann::ordered_json&, std::string&, std::string&);
template bool VansJsonDocumentCodec::Parse(const std::string&, nlohmann::json&, std::string&);
template bool VansJsonDocumentCodec::Parse(const std::string&, nlohmann::ordered_json&, std::string&);
}
