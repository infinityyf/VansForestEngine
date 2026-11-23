#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../Util/VansFileFingerprint.h"

namespace VansGraphics
{
    // 仅由显式自动验收环境变量启用；数据只定义观察相机，不写作者 Transform。
    class VansEditorAutomationCameraRoute
    {
    public:
        struct Key {double seconds=0;glm::vec3 position{},rotation{};};
        std::string source;
        uint64_t sourceFnv1a64=0;
        std::vector<Key> keys;
        uint32_t warmupCycles=1;
        double Duration() const {return keys.back().seconds;}
        static VansEditorAutomationCameraRoute Load(const std::filesystem::path& path)
        {
            VansEditorAutomationCameraRoute result;result.source=std::filesystem::absolute(path).u8string();
            Vans::VansScopedIOContext context(Vans::VansIODomain::SessionDiagnostics, "Editor.LoadCameraRoute");
            std::string bytes;
            std::string error;
            if (!Vans::VansFileStorage::ReadAllBytes(path, bytes, error))
                throw std::runtime_error("Camera route cannot be read. " + error);
            const auto input=nlohmann::json::parse(bytes);
            result.sourceFnv1a64=Vans::ComputeMemoryFnv1a64(bytes.data(),bytes.size());
            result.warmupCycles=input.value("warmupCycles",1u);
            if(result.warmupCycles<1 || result.warmupCycles>8)throw std::runtime_error("Invalid camera-route warmup cycles");
            const auto vector=[](const nlohmann::json& value)
            {
                if(!value.is_array() || value.size()!=3)throw std::runtime_error("Camera route requires XYZ vectors");
                glm::vec3 output(value[0].get<float>(),value[1].get<float>(),value[2].get<float>());
                for(int axis=0;axis<3;++axis)if(!std::isfinite(output[axis]))throw std::runtime_error("Nonfinite camera-route pose");
                return output;
            };
            for(const auto& key:input.at("keys"))
            {
                Key decoded{key.at("seconds").get<double>(),vector(key.at("position")),vector(key.at("rotation"))};
                if(!std::isfinite(decoded.seconds) || decoded.seconds<0 ||
                    (!result.keys.empty() && decoded.seconds<=result.keys.back().seconds))
                    throw std::runtime_error("Camera-route time must increase strictly");
                result.keys.push_back(decoded);
            }
            if(result.keys.size()<2 || result.keys.size()>256 || result.keys.front().seconds!=0 ||
                result.Duration()<1 || result.Duration()>3600)throw std::runtime_error("Invalid camera-route duration or key count");
            if(glm::length(result.keys.front().position-result.keys.back().position)>.001f)
                throw std::runtime_error("Acceptance camera route must return to its start");
            for(int axis=0;axis<3;++axis)
                if(std::abs(std::remainder(double(result.keys.back().rotation[axis]-result.keys.front().rotation[axis]),360.))>.001)
                    throw std::runtime_error("Acceptance camera-route rotation does not close");
            return result;
        }
        Key Evaluate(double elapsed) const
        {
            const double seconds=std::fmod(std::max(0.,elapsed),Duration());
            const auto upper=std::upper_bound(keys.begin(),keys.end(),seconds,[](double t,const Key& key){return t<key.seconds;});
            if(upper==keys.end())return keys.back();
            const auto& lower=*(upper-1);
            const float fraction=float((seconds-lower.seconds)/(upper->seconds-lower.seconds));
            // A hold must publish the key values exactly. Even equal inputs to
            // glm::mix can round differently as the fraction changes.
            const auto position = lower.position == upper->position
                ? lower.position : glm::mix(lower.position, upper->position, fraction);
            const auto rotation = lower.rotation == upper->rotation
                ? lower.rotation : glm::mix(lower.rotation, upper->rotation, fraction);
            return {seconds, position, rotation};
        }
    };
}
