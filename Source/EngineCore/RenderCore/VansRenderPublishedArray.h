#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

namespace VansGraphics
{
    class VansRenderFrameAdmission;
    // 页内值从不暴露可写引用；修改先在局部值完成，再原子提交到 COW 页。
    // 已发布帧继续持有原页；校验证据只能由真正准入边界建立。
    template<class T, std::size_t PageSize = 64>
    class VansRenderPublishedArray final
    {
        static_assert(PageSize > 0, "Published pages require positive capacity");
        friend class VansRenderFrameAdmission;
        struct Page
        {
            std::vector<T> values;
            mutable std::shared_ptr<const void> validation;
            mutable bool validationCurrent = false;
            Page() { values.reserve(PageSize); }
        };
        struct ValidationCell
        {
            std::shared_ptr<const void> proof;
            std::vector<std::size_t> dirtyPages;
            bool current = false;
        };
        std::vector<std::shared_ptr<Page>> m_Pages;
        mutable std::shared_ptr<ValidationCell> m_Validation = std::make_shared<ValidationCell>();
        std::size_t m_Size = 0;

        void WriteValidationCell()
        {
            if (!m_Validation) m_Validation = std::make_shared<ValidationCell>();
            else if (!m_Validation.unique()) m_Validation = std::make_shared<ValidationCell>(*m_Validation);
            m_Validation->current = false;
        }

        Page& WritePage(std::size_t index)
        {
            WriteValidationCell();
            auto& dirty = m_Validation->dirtyPages;
            if (std::find(dirty.begin(), dirty.end(), index) == dirty.end()) dirty.push_back(index);
            auto& page = m_Pages[index];
            if (!page.unique()) page = std::make_shared<Page>(*page);
            page->validationCurrent = false;
            return *page;
        }
    public:
        VansRenderPublishedArray() = default;
        VansRenderPublishedArray(const VansRenderPublishedArray&) = default;
        VansRenderPublishedArray& operator=(const VansRenderPublishedArray&) = default;
        VansRenderPublishedArray(VansRenderPublishedArray&& other) noexcept
            : m_Pages(std::move(other.m_Pages)), m_Validation(std::move(other.m_Validation)), m_Size(std::exchange(other.m_Size, 0)) {}
        VansRenderPublishedArray& operator=(VansRenderPublishedArray&& other) noexcept
        {
            m_Pages = std::move(other.m_Pages); m_Validation = std::move(other.m_Validation);
            m_Size = std::exchange(other.m_Size, 0); return *this;
        }
        using value_type = T;
        static constexpr std::size_t PageCapacity = PageSize;
        class const_iterator
        {
            const VansRenderPublishedArray* m_Owner = nullptr;
            std::size_t m_Index = 0;
        public:
            using iterator_category = std::random_access_iterator_tag;
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using pointer = const T*;
            using reference = const T&;
            const_iterator() = default;
            const_iterator(const VansRenderPublishedArray* owner, std::size_t index) : m_Owner(owner), m_Index(index) {}
            reference operator*() const { return (*m_Owner)[m_Index]; }
            pointer operator->() const { return &**this; }
            reference operator[](difference_type n) const { return *(*this + n); }
            const_iterator& operator++() { ++m_Index; return *this; }
            const_iterator operator++(int) { auto old = *this; ++*this; return old; }
            const_iterator& operator--() { --m_Index; return *this; }
            const_iterator operator--(int) { auto old = *this; --*this; return old; }
            const_iterator& operator+=(difference_type n) { m_Index = std::size_t(difference_type(m_Index) + n); return *this; }
            const_iterator& operator-=(difference_type n) { return *this += -n; }
            friend const_iterator operator+(const_iterator i, difference_type n) { return i += n; }
            friend const_iterator operator+(difference_type n, const_iterator i) { return i += n; }
            friend const_iterator operator-(const_iterator i, difference_type n) { return i -= n; }
            friend difference_type operator-(const_iterator a, const_iterator b) { return difference_type(a.m_Index) - difference_type(b.m_Index); }
            friend bool operator==(const_iterator a, const_iterator b) { return a.m_Owner == b.m_Owner && a.m_Index == b.m_Index; }
            friend bool operator!=(const_iterator a, const_iterator b) { return !(a == b); }
            friend bool operator<(const_iterator a, const_iterator b) { return a.m_Index < b.m_Index; }
            friend bool operator>(const_iterator a, const_iterator b) { return b < a; }
            friend bool operator<=(const_iterator a, const_iterator b) { return !(b < a); }
            friend bool operator>=(const_iterator a, const_iterator b) { return !(a < b); }
        };

        bool empty() const { return m_Size == 0; }
        std::size_t size() const { return m_Size; }
        const T& operator[](std::size_t index) const { return m_Pages[index / PageSize]->values[index % PageSize]; }
        void Set(std::size_t index, T value)
        { WritePage(index / PageSize).values[index % PageSize] = std::move(value); }
        template<class EditValue> void Edit(std::size_t index, EditValue&& edit)
        {
            T value = (*this)[index];
            std::forward<EditValue>(edit)(value);
            Set(index, std::move(value));
        }
        const T& front() const { return (*this)[0]; }
        const T& back() const { return (*this)[m_Size - 1]; }
        const_iterator begin() const { return {this, 0}; }
        const_iterator end() const { return {this, m_Size}; }
        void reserve(std::size_t count) { m_Pages.reserve((count + PageSize - 1) / PageSize); }
        void clear() { WriteValidationCell(); m_Validation->dirtyPages.clear(); m_Pages.clear(); m_Size = 0; }
        void swap(VansRenderPublishedArray& other) noexcept
        { m_Pages.swap(other.m_Pages); m_Validation.swap(other.m_Validation); std::swap(m_Size, other.m_Size); }
        template<class... Args> void emplace_back(Args&&... args)
        {
            const auto pageIndex = m_Size / PageSize;
            if (pageIndex == m_Pages.size()) m_Pages.push_back(std::make_shared<Page>());
            auto& values = WritePage(pageIndex).values;
            values.emplace_back(std::forward<Args>(args)...);
            ++m_Size;
        }
        void push_back(const T& value) { emplace_back(value); }
        void push_back(T&& value) { emplace_back(std::move(value)); }
        void pop_back()
        {
            WritePage((m_Size - 1) / PageSize).values.pop_back();
            --m_Size;
            if (m_Size % PageSize == 0) m_Pages.pop_back();
        }
        const_iterator insert(const_iterator position, T value)
        {
            const auto index = std::size_t(position - begin());
            if (index == m_Size) push_back(std::move(value));
            else
            {
                emplace_back(back());
                for (auto next = m_Size - 1; next > index; --next) Set(next, (*this)[next - 1]);
                Set(index, std::move(value));
            }
            return {this, index};
        }
        const_iterator erase(const_iterator position)
        {
            const auto index = std::size_t(position - begin());
            for (auto next = index + 1; next < m_Size; ++next) Set(next - 1, (*this)[next]);
            pop_back();
            return {this, index};
        }
        // 删除的尾页由消费者通过 size 变化处理；现存页只发布真正变化的页。
        template<class ReadPage> void ForEachChangedPage(const VansRenderPublishedArray& previous, ReadPage&& read) const
        {
            if (m_Validation == previous.m_Validation) return;
            for (std::size_t page = 0; page < m_Pages.size(); ++page)
                if (page >= previous.m_Pages.size() || m_Pages[page] != previous.m_Pages[page])
                    read(page * PageSize, m_Pages[page]->values.data(), m_Pages[page]->values.size());
        }
        std::size_t PageCount() const { return m_Pages.size(); }
        const void* PageIdentity(std::size_t index) const { return m_Pages[index / PageSize].get(); }
    };
}
