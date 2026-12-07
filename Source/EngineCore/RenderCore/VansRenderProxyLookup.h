#pragma once

#include "VansRenderProxyHandle.h"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace VansGraphics
{
    // 槽号定位、完整句柄匹配；每槽的链保留不同 generation 及重复键。
    // 值连续存储，插入可能使已有值指针失效；不拥有代理生命周期。
    template<class Value>
    class VansRenderProxyLookup final
    {
    public:
        void Reserve(std::size_t count) { m_Records.reserve(count); m_Heads.reserve(count); }
        void Clear() { m_Records.clear(); m_Heads.clear(); }
        bool Empty() const { return m_Records.empty(); }

        const Value* Find(VansRenderProxyHandle handle) const
        {
            if (!handle.IsValid() || handle.index >= m_Heads.size()) return nullptr;
            for (auto i = m_Heads[handle.index]; i != UINT32_MAX; i = m_Records[i].next)
                if (m_Records[i].handle == handle) return &m_Records[i].value;
            return nullptr;
        }
        Value* Find(VansRenderProxyHandle handle)
        {
            return const_cast<Value*>(std::as_const(*this).Find(handle));
        }
        Value* Emplace(VansRenderProxyHandle handle, Value value)
        {
            if (!handle.IsValid()) return nullptr;
            if (m_Records.size() == UINT32_MAX) throw std::length_error("Render proxy lookup is full");
            if (handle.index >= m_Heads.size())
                m_Heads.resize((std::max)(std::size_t(handle.index) + 1,
                    m_Heads.size() + m_Heads.size() / 2 + 64), UINT32_MAX);
            const auto index = static_cast<std::uint32_t>(m_Records.size());
            m_Records.push_back({handle, m_Heads[handle.index], std::move(value)});
            m_Heads[handle.index] = index;
            return &m_Records.back().value;
        }
        std::pair<Value*, bool> TryEmplace(VansRenderProxyHandle handle)
        {
            if (auto* found = Find(handle)) return {found, false};
            auto* value = Emplace(handle, Value{});
            return {value, value != nullptr};
        }
        // 只断开目标键并修复末项的链；不扫描所有记录或重建整个 heads 表。
        bool Erase(VansRenderProxyHandle handle)
        {
            if (!handle.IsValid() || handle.index >= m_Heads.size()) return false;
            auto* link = &m_Heads[handle.index];
            while (*link != UINT32_MAX && m_Records[*link].handle != handle) link = &m_Records[*link].next;
            if (*link == UINT32_MAX) return false;
            const auto removed = *link;
            *link = m_Records[removed].next;
            const auto last = static_cast<std::uint32_t>(m_Records.size() - 1);
            if (removed != last)
            {
                auto moved = std::move(m_Records.back());
                auto* movedLink = &m_Heads[moved.handle.index];
                while (*movedLink != last) movedLink = &m_Records[*movedLink].next;
                *movedLink = removed;
                m_Records[removed] = std::move(moved);
            }
            m_Records.pop_back();
            return true;
        }
        template<class Visitor>
        void ForEach(VansRenderProxyHandle handle, Visitor&& visit) const
        {
            if (!handle.IsValid() || handle.index >= m_Heads.size()) return;
            for (auto i = m_Heads[handle.index]; i != UINT32_MAX; i = m_Records[i].next)
                if (m_Records[i].handle == handle) visit(m_Records[i].value);
        }


        template<class Visitor>
        void VisitValues(Visitor&& visit)
        {
            for (auto& record : m_Records) visit(record.value);
        }
        // Compact only when a key is actually removed. Rebuild all slot chains
        // after compaction; value pointers may not survive an erase.
        template<class Predicate>
        void EraseIf(Predicate&& remove)
        {
            std::size_t first = 0;
            while (first < m_Records.size() && !remove(m_Records[first].handle, m_Records[first].value)) ++first;
            if (first == m_Records.size()) return;
            auto output = first;
            for (auto input = first + 1; input < m_Records.size(); ++input)
                if (!remove(m_Records[input].handle, m_Records[input].value))
                    m_Records[output++] = std::move(m_Records[input]);
            m_Records.erase(m_Records.begin() + output, m_Records.end());
            std::fill(m_Heads.begin(), m_Heads.end(), UINT32_MAX);
            for (std::uint32_t i = 0; i < m_Records.size(); ++i)
            {
                auto& record = m_Records[i];
                record.next = m_Heads[record.handle.index];
                m_Heads[record.handle.index] = i;
            }
        }

    private:
        struct Record
        {
            VansRenderProxyHandle handle;
            std::uint32_t next;
            Value value;
        };
        std::vector<std::uint32_t> m_Heads;
        std::vector<Record> m_Records;
    };
}
