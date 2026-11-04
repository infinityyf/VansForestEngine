#pragma once

#include "VansScriptContext.h"
#include <cstdint>
#include <vector>

// Main 所有者内的派生组件视图；不保存第二份组件状态或负责其生命周期。
// 对象集合变化或 AddComponent 发布后重新按原对象顺序/首个类型匹配构建。
template<typename T>
class VansScriptComponentView
{
public:
    const std::vector<T*>& Refresh(const std::vector<VansScriptObject*>& objects,
        std::uint64_t objectRevision,std::uint64_t membershipRevision)
    {
        if (!m_Initialized || m_ObjectRevision!=objectRevision || m_MembershipRevision!=membershipRevision)
        {
            m_Initialized=false;
            m_Items.clear();
            for (const auto* object:objects)
                if (object)
                    if (auto* component=object->template GetComponent<T>()) m_Items.push_back(component);
            m_ObjectRevision=objectRevision;m_MembershipRevision=membershipRevision;m_Initialized=true;
        }
        return m_Items;
    }
    void Clear()
    {
        m_Items.clear();m_Initialized=false;
    }
private:
    std::vector<T*> m_Items;
    std::uint64_t m_ObjectRevision=0,m_MembershipRevision=0;
    bool m_Initialized=false;
};
