#pragma once

#include "VansTransform.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <utility>
#include <queue>
#include <unordered_set>
#include <vector>

namespace Vans
{
class VansTransformStore final
{
public:
	static std::uint32_t Allocate();
	static void Release(std::uint32_t id);

	static const VansTransform& Read(std::uint32_t id);
	static void Write(std::uint32_t id, const VansTransform& transform);
    // 独立订阅不消费物理 dirty；解除订阅会等待正在执行的投递回调。
    // 回调仅投递 ID，不得重入订阅注册/注销或修改 TransformStore。
    using ValueChangeObserver = std::function<void(std::uint32_t id, std::uint32_t generation)>;
    static std::uint64_t AddValueChangeObserver(ValueChangeObserver observer);
    static void RemoveValueChangeObserver(std::uint64_t token);
	// 值变化与旧物理同步 dirty 的语义独立。重复写入同一位模式不会推进值版本。
	static std::uint64_t GetValueRevision(std::uint32_t id) { return m_ValueRevisions[id]; }

	static void MarkDirty(std::uint32_t id);
	static bool IsDirty(std::uint32_t id);
	static void ClearDirty();

	static std::uint32_t GetGeneration(std::uint32_t id);
	static std::uint64_t GetRevision();
	static std::uint64_t GetTransformRevision(std::uint32_t id);
	static bool IsAllocated(std::uint32_t id);

private:
	static std::uint64_t AdvanceRevision();
    static void PublishValueChange(std::uint32_t id, std::uint32_t generation);
    static std::mutex m_ObserverMutex;
    static std::vector<std::pair<std::uint64_t, ValueChangeObserver>> m_ValueChangeObservers;
    static std::uint64_t m_NextObserverToken;

	static std::vector<VansTransform> m_Transforms;
	static std::vector<std::uint32_t> m_Generations;
	static std::vector<std::uint64_t> m_TransformRevisions;
	static std::vector<std::uint64_t> m_ValueRevisions;
	static std::vector<std::uint8_t> m_Allocated;
	static std::vector<std::uint8_t> m_Dirty;
	static std::vector<std::uint32_t> m_DirtyIds;
	static std::queue<std::uint32_t> m_FreeIds;
	static std::uint64_t m_Revision;

#ifdef _DEBUG
	static std::unordered_set<std::uint32_t> m_AllocatedIds;
#endif
};
}
