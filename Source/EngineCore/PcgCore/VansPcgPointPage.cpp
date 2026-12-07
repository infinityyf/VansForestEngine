#include "VansPcgPointPage.h"
#include "../Util/VansFileFingerprint.h"
#include <cstring>
#include <mutex>
#include <limits>
#include <stdexcept>

namespace Vans
{
static_assert(sizeof(VansPcgPointPage::PackedPoint)==48);
struct VansPcgPointPage::Backing
{
    std::vector<std::shared_ptr<const std::vector<PackedPoint>>> chunks;
    std::size_t count=0;
    std::uint64_t hash=ComputeMemoryFnv1a64(nullptr,0);
    std::shared_ptr<const Storage> storage;
    mutable std::mutex mutex;
    mutable std::weak_ptr<const Points> decoded;
    mutable std::shared_ptr<const Points> resident;
};
VansPcgPointPage::VansPcgPointPage():m_Backing(std::make_shared<Backing>()){}
VansPcgPointPage::VansPcgPointPage(const Points& points){Reset(points);}
void VansPcgPointPage::Reset(const Points& points)
{
    auto backing=std::make_shared<Backing>();
    auto packed=std::make_shared<std::vector<PackedPoint>>();packed->reserve(points.size());
    for(const auto& point:points)packed->push_back({point.id,point.position,point.scale,point.rotation});
    backing->count=points.size();backing->hash=ComputeMemoryFnv1a64(packed->data(),packed->size()*sizeof(PackedPoint));
    backing->chunks.push_back(std::move(packed));m_Backing=std::move(backing);
}
VansPcgPointPage VansPcgPointPage::Concatenate(const std::vector<VansPcgPointPage>& pages)
{
    std::vector<PackedSnapshot> snapshots;snapshots.reserve(pages.size());
    std::size_t count=0,chunks=0;
    for(const auto& page:pages)
    {
        if(page.empty())continue;
        auto snapshot=page.SnapshotPacked();
        // SnapshotPacked captures the backing under its lock. A cold storage page
        // has no memory chunks; decode that page once without racing SetStorage.
        if(snapshot.chunks.empty())
        {
            VansPcgPointPage packed(*page.Read());snapshot=packed.SnapshotPacked();
        }
        if(snapshot.count>std::numeric_limits<std::size_t>::max()-count ||
            snapshot.chunks.size()>std::numeric_limits<std::size_t>::max()-chunks)
            throw std::length_error("PCG point page concatenation exceeds its address space");
        count+=snapshot.count;chunks+=snapshot.chunks.size();snapshots.push_back(std::move(snapshot));
    }
    VansPcgPointPage result;auto& backing=*result.m_Backing;
    backing.count=count;backing.chunks.reserve(chunks);
    for(const auto& snapshot:snapshots)for(const auto& chunk:snapshot.chunks)
    {
        backing.hash=ContinueMemoryFnv1a64(backing.hash,chunk->data(),chunk->size()*sizeof(PackedPoint));
        backing.chunks.push_back(chunk);
    }
    return result;
}
std::size_t VansPcgPointPage::size() const {return m_Backing->count;}
std::shared_ptr<const VansPcgPointPage::Points> VansPcgPointPage::Read() const
{
    std::unique_lock<std::mutex> lock(m_Backing->mutex);
    if(auto points=m_Backing->decoded.lock())return points;
    if(m_Backing->storage)
    {
        const auto storage=m_Backing->storage;lock.unlock();
        auto points=storage->Read();PublishRead(points);return points;
    }
    auto points=std::make_shared<Points>();points->reserve(size());
    for(const auto& chunk:m_Backing->chunks)for(const auto& record:*chunk)
    {VansPcgPoint point;point.id=record.id;point.position=record.position;point.scale=record.scale;point.rotation=record.rotation;points->push_back(point);}
    m_Backing->decoded=points;return points;
}
std::shared_ptr<const VansPcgPointPage::Points> VansPcgPointPage::TryRead() const
{std::lock_guard<std::mutex> lock(m_Backing->mutex);return m_Backing->decoded.lock();}
void VansPcgPointPage::PublishRead(std::shared_ptr<const Points> points) const
{
    if(!points || points->size()!=size())throw std::runtime_error("PCG point page storage returned a foreign extent");
    std::lock_guard<std::mutex> lock(m_Backing->mutex);m_Backing->decoded=std::move(points);
}
VansPcgPointPage::PackedSnapshot VansPcgPointPage::SnapshotPacked() const
{std::lock_guard<std::mutex> lock(m_Backing->mutex);return {m_Backing->chunks,size(),m_Backing->hash};}
void VansPcgPointPage::SetStorage(std::shared_ptr<const Storage> storage) const
{
    if(!storage)throw std::invalid_argument("PCG point page requires an owned storage source");
    std::lock_guard<std::mutex> lock(m_Backing->mutex);m_Backing->storage=std::move(storage);m_Backing->chunks.clear();
}
std::shared_ptr<const VansPcgPointPage::Storage> VansPcgPointPage::GetStorage() const
{std::lock_guard<std::mutex> lock(m_Backing->mutex);return m_Backing->storage;}
bool VansPcgPointPage::SameContent(const VansPcgPointPage& other) const
{return m_Backing==other.m_Backing || (size()==other.size() && m_Backing->hash==other.m_Backing->hash);}
void VansPcgPointPage::SetResident(bool resident) const
{
    const auto points=resident?Read():std::shared_ptr<const Points>{};
    std::lock_guard<std::mutex> lock(m_Backing->mutex);m_Backing->resident=points;
}
}
