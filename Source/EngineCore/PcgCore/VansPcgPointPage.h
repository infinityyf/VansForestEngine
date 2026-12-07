#pragma once
#include "VansPcgPointGenerator.h"
#include <iterator>
#include <memory>

namespace Vans
{
// 每个变体页持有紧凑不可变记录；只有驻留页或临时读取者保留解码后的点数组。
// 树的类型合批只拼接共享块引用，不复制第二份全场点数组。
class VansPcgPointPage
{
public:
    using Points=std::vector<VansPcgPoint>;
    struct PackedPoint
    {
        std::uint64_t id;
        std::array<float,3> position,scale;
        std::array<float,4> rotation;
    };
    using PackedPoints=std::vector<PackedPoint>;
    struct PackedSnapshot
    {
        std::vector<std::shared_ptr<const PackedPoints>> chunks;
        std::size_t count=0;
        std::uint64_t hash=0;
    };
    // 存储实现由植被数据 owner 提供，点页不依赖渲染、队列或文件路径。
    class Storage
    {
    public:
        virtual ~Storage()=default;
        virtual std::shared_ptr<const Points> Read() const=0;
    };
    class Iterator
    {
    public:
        using iterator_category=std::forward_iterator_tag;
        using value_type=VansPcgPoint;
        using difference_type=std::ptrdiff_t;
        using pointer=const VansPcgPoint*;
        using reference=const VansPcgPoint&;
        Iterator(std::shared_ptr<const Points> points,std::size_t index):m_Points(std::move(points)),m_Index(index){}
        reference operator*() const {return (*m_Points)[m_Index];}
        pointer operator->() const {return &**this;}
        Iterator& operator++(){++m_Index;return *this;}
        Iterator operator++(int){auto old=*this;++*this;return old;}
        bool operator==(const Iterator& b) const {return m_Index==b.m_Index;}
        bool operator!=(const Iterator& b) const {return !(*this==b);}
    private:
        std::shared_ptr<const Points> m_Points;
        std::size_t m_Index;
    };
    VansPcgPointPage();
    explicit VansPcgPointPage(const Points& points);
    void Reset(const Points& points);
    static VansPcgPointPage Concatenate(const std::vector<VansPcgPointPage>& pages);
    std::size_t size() const;
    bool empty() const {return size()==0;}
    std::shared_ptr<const Points> Read() const;
    std::shared_ptr<const Points> TryRead() const;
    void PublishRead(std::shared_ptr<const Points> points) const;
    PackedSnapshot SnapshotPacked() const;
    void SetStorage(std::shared_ptr<const Storage> storage) const;
    std::shared_ptr<const Storage> GetStorage() const;
    bool SameContent(const VansPcgPointPage& other) const;
    void SetResident(bool resident) const;
    Iterator begin() const {return {Read(),0};}
    Iterator end() const {return {{},size()};}
private:
    struct Backing;
    std::shared_ptr<Backing> m_Backing;
};
}
