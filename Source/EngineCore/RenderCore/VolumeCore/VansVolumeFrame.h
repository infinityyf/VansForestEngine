#pragma once

#include "../../SceneCore/VansSceneSparseVolumeConfig.h"
#include <glm/glm.hpp>
#include <memory>
#include <cstdint>

namespace Vans { class VansContentLocator; }

namespace VansGraphics
{
// 版本由资源批次发布的 locator 所有权标识，旧帧持有不可变引用直至退役。
struct VansVolumeFrame
{
    std::shared_ptr<const Vans::VansContentLocator> source;
    Vans::VansSceneSparseVolumeConfig settings;
    glm::mat4 localToWorld{1};
    double timeSeconds=0;
    uint64_t instance=0;
};
}
