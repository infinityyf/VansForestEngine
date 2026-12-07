#pragma once

#include "VansRuntimeHandle.h"
#include <functional>

namespace Vans
{
// 只由修改点发布；观察者投递 dirty 输入，不在回调中重入源 owner。
enum class VansRuntimeSourceChangeKind : std::uint8_t
{
    EntityCreated,
    EntityDestroyed,
    EntityHierarchy,
    EntityActivity,
    EntitiesCleared,
    ComponentAdded,
    ComponentRemoved,
    ComponentEnabled,
    ComponentsCleared,
    ComponentValue
};
struct VansRuntimeSourceChange
{
    VansRuntimeSourceChangeKind kind;
    VansEntityHandle entity;
    VansComponentHandle component;
};
using VansRuntimeSourceChangeObserver = std::function<void(const VansRuntimeSourceChange&)>;
}
