#include "VansPcgInstanceTile.h"
#include "VansPcgRecipeAsset.h"
#include "VansPcgRuntimePolicy.h"
#include "../Util/VansFileFingerprint.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <set>
#include <string_view>

namespace Vans
{
namespace
{
constexpr std::uint32_t MaximumRecords=1048576;
constexpr std::size_t MaximumTileBytes=256u*1024u*1024u;
struct Writer
{
    std::string bytes;
    void Unsigned(std::uint32_t value,unsigned width)
    {
        for(unsigned i=0;i<width;++i) bytes.push_back(char(value>>(8*i)));
    }
    void U32(std::uint32_t value) { Unsigned(value,4); }
    void Text(std::string_view value,unsigned width=4)
    {
        if(value.size()>4096) throw std::runtime_error("PCG tile string exceeds its limit");
        Unsigned(static_cast<std::uint32_t>(value.size()),width);
        bytes.append(value);
    }
    template<std::size_t N> void Floats(const std::array<float,N>& values)
    {for(float f:values){std::uint32_t bits;std::memcpy(&bits,&f,4);U32(bits);}}
};
struct Reader
{
    const std::string& bytes;std::size_t cursor=0;
    std::uint32_t Unsigned(unsigned width)
    {
        if(width>bytes.size()-cursor) throw std::runtime_error("Truncated PCG instance tile");
        std::uint32_t value=0;
        for(unsigned i=0;i<width;++i) value|=std::uint32_t(std::uint8_t(bytes[cursor++]))<<(8*i);
        return value;
    }
    std::uint32_t U32() { return Unsigned(4); }
    std::string Text(unsigned width=4)
    {
        const auto n=Unsigned(width);
        if(n>4096 || n>bytes.size()-cursor)throw std::runtime_error("Invalid PCG tile string");
        auto s=bytes.substr(cursor,n);cursor+=n;return s;
    }
    template<std::size_t N> void Floats(std::array<float,N>& values)
    {for(float& f:values){const auto bits=U32();std::memcpy(&f,&bits,4);}}
};
template<class T> void WriteTransform(Writer& w,const T& value) {w.Floats(value.position);w.Floats(value.rotation);w.Floats(value.scale);}
template<class T> void ReadTransform(Reader& r,T& value) {r.Floats(value.position);r.Floats(value.rotation);r.Floats(value.scale);}
unsigned VariantIndexWidth(std::uint32_t count)
{
    if(count==1) return 0;
    if(count<=256) return 1;
    if(count<=65536) return 2;
    return 4;
}

// Fixed grass shares the ID prefix and the sorted variant names within this block.
// IDs are byte strings; neither decimal suffixes nor uniform transforms are assumed.
void WriteFixedGrass(Writer& writer,const std::vector<VansPcgAuthoredInstance>& fixed)
{
    std::string_view prefix=fixed.front().id;
    std::map<std::string_view,std::uint32_t> variants;
    std::uint64_t expandedBytes=16;
    for(const auto& record:fixed)
    {
        if(record.id.size()>4096 || record.variant.size()>4096) throw std::runtime_error("PCG tile string exceeds its limit");
        expandedBytes+=48+record.id.size()+record.variant.size();
        if(expandedBytes>MaximumTileBytes) throw std::runtime_error("PCG fixed grass exceeds its decoded byte budget");
        const auto end=std::mismatch(prefix.begin(),prefix.end(),record.id.begin(),record.id.end()).first;
        prefix=prefix.substr(0,static_cast<std::size_t>(end-prefix.begin()));
        variants.emplace(record.variant,0);
    }
    writer.bytes="PCGF";
    writer.U32(static_cast<std::uint32_t>(fixed.size()));
    writer.U32(static_cast<std::uint32_t>(variants.size()));
    std::uint32_t index=0;
    for(auto& item:variants)
    {
        item.second=index++;
        writer.Text(item.first,2);
    }
    writer.Text(prefix,2);
    const unsigned width=VariantIndexWidth(index);
    for(const auto& record:fixed)
    {
        if(width) writer.Unsigned(variants.at(record.variant),width);
        writer.Text(std::string_view(record.id).substr(prefix.size()),2);
        WriteTransform(writer,record);
    }
}

void ReadFixedGrass(Reader& reader,const VansPcgInstanceTile& tile,VansPcgInstanceTileRecords& records)
{
    const auto count=reader.U32();
    const auto variantCount=reader.U32();
    if(!count || count!=tile.fixedCount || tile.addedCount || tile.editCount || count>MaximumRecords ||
        !variantCount || variantCount>count || count>(reader.bytes.size()-reader.cursor)/42)
        throw std::runtime_error("Invalid PCG fixed grass counts");
    std::vector<std::string> variants;
    variants.reserve(variantCount);
    for(std::uint32_t i=0;i<variantCount;++i)
    {
        auto name=reader.Text(2);
        if(name.empty() || (!variants.empty() && name<=variants.back())) throw std::runtime_error("Invalid PCG grass variant table");
        variants.push_back(std::move(name));
    }
    const auto prefix=reader.Text(2);
    const unsigned width=VariantIndexWidth(variantCount);
    std::uint64_t expandedBytes=16;
    records.fixed.reserve(count);
    for(std::uint32_t i=0;i<count;++i)
    {
        const auto index=reader.Unsigned(width);
        if(index>=variants.size()) throw std::runtime_error("Invalid PCG grass variant index");
        const auto suffix=reader.Text(2);
        const auto idSize=prefix.size()+suffix.size();
        expandedBytes+=48+idSize+variants[index].size();
        if(idSize>4096 || expandedBytes>MaximumTileBytes) throw std::runtime_error("Invalid decoded PCG grass record size");
        auto& record=records.fixed.emplace_back();
        record.id=prefix+suffix;
        record.variant=variants[index];
        ReadTransform(reader,record);
    }
}
template<class T> bool ValidTransform(const T& value)
{
    for(float v:value.position)if(!std::isfinite(v))return false;
    for(float v:value.rotation)if(!std::isfinite(v))return false;
    for(float v:value.scale)if(!std::isfinite(v)||v<=0)return false;
    double q=0;for(float v:value.rotation)q+=double(v)*v;
    return std::abs(q-1)<.001;
}
bool ValidateRecords(const VansPcgInstanceTileKey& key,const VansPcgInstanceTileRecords& records,std::string& error)
{
    if(records.Empty() || records.fixed.size()+records.added.size()+records.edits.size()>MaximumRecords)
    {error="PCG instance tile is empty or exceeds its record budget";return false;}
    std::unordered_set<std::string> ids;
    for(const auto* list:{&records.fixed,&records.added})for(const auto& value:*list)
    {
        VansPcgInstanceTileKey owner;
        if(value.id.empty() || value.variant.empty() || !ids.insert(value.id).second || !ValidTransform(value) ||
            !PcgInstanceTileKey(value.position,owner) || !(owner==key))
        {error="PCG authored record has an invalid identity, transform or tile owner";return false;}
    }
    ids.clear();
    for(const auto& value:records.edits)
    {
        std::uint64_t id=0;VansPcgInstanceTileKey owner;
        if(!VansPcgPointGenerator::ReadPointIdText(value.target,id) || !ids.insert(value.target).second ||
            value.kind<VansPcgOverrideKind::Remove || value.kind>VansPcgOverrideKind::Lock ||
            (value.kind==VansPcgOverrideKind::Lock)!=!value.variant.empty() || !ValidTransform(value) ||
            !PcgInstanceTileKey(value.anchor,owner) || !(owner==key))
        {error="PCG override has an invalid identity, transform or anchor owner";return false;}
    }
    return true;
}
VansPcgBounds Influence(const VansPcgInstanceTileKey& key,const VansPcgInstanceTileRecords& records)
{
    auto b=PcgInstanceTileBounds(key);
    for(const auto& value:records.edits)
    {
        VansPcgInstanceTileKey destination;
        if(!PcgInstanceTileKey(value.position,destination))continue;
        const auto bounds=PcgInstanceTileBounds(destination);
        for(int axis=0;axis<2;++axis){b.min[axis]=std::min(b.min[axis],bounds.min[axis]);b.max[axis]=std::max(b.max[axis],bounds.max[axis]);}
    }
    return b;
}
}
bool PcgInstanceTileKey(const std::array<float,3>& position,VansPcgInstanceTileKey& key)
{
    const double x=std::floor(double(position[0])/VansPcgInstanceTileSize),z=std::floor(double(position[2])/VansPcgInstanceTileSize);
    if(!std::isfinite(x)||!std::isfinite(z)||std::abs(x)>MaximumExactPcgCellCoordinate||std::abs(z)>MaximumExactPcgCellCoordinate)return false;
    key={std::int64_t(x),std::int64_t(z)};return true;
}
VansPcgBounds PcgInstanceTileBounds(const VansPcgInstanceTileKey& key)
{return {{float(double(key.x)*VansPcgInstanceTileSize),float(double(key.z)*VansPcgInstanceTileSize)},
    {float((double(key.x)+1)*VansPcgInstanceTileSize),float((double(key.z)+1)*VansPcgInstanceTileSize)}};}
bool BuildPcgInstanceTile(VansPlantCategory category,const VansPcgInstanceTileKey& key,const VansPcgInstanceTileRecords& records,VansPcgInstanceTile& tile,std::string& error)
try
{
    error.clear();if(!ValidateRecords(key,records,error))return false;
    Writer w;
    if(category==VansPlantCategory::Grass && records.added.empty() && records.edits.empty())
        WriteFixedGrass(w,records.fixed);
    else
    {
        w.bytes="PCGT";w.U32(std::uint32_t(records.fixed.size()));w.U32(std::uint32_t(records.added.size()));w.U32(std::uint32_t(records.edits.size()));
        for(const auto* list:{&records.fixed,&records.added})for(const auto& value:*list){w.Text(value.id);w.Text(value.variant);WriteTransform(w,value);}
        for(const auto& value:records.edits){w.Text(value.target);w.U32(std::uint32_t(value.kind));WriteTransform(w,value);w.Text(value.variant);w.Floats(value.anchor);}
    }
    if(w.bytes.size()>MaximumTileBytes){error="PCG instance tile exceeds its byte budget";return false;}
    const auto hash=ComputeMemoryFnv1a64(w.bytes.data(),w.bytes.size());
    tile={VansPcgPointGenerator::PointIdText(hash),std::uint32_t(records.fixed.size()),std::uint32_t(records.added.size()),std::uint32_t(records.edits.size()),Influence(key,records),std::make_shared<const std::string>(std::move(w.bytes))};
    return true;
}
catch(const std::exception& e){error=e.what();return false;}
bool ReadPcgInstanceTile(const VansPcgInstanceTileKey& key,const VansPcgInstanceTile& tile,VansPcgInstanceTileRecords& records,std::string& error)
try
{
    error.clear();if(!tile.payload || tile.payload->size()<16 || tile.payload->size()>MaximumTileBytes ||
        VansPcgPointGenerator::PointIdText(ComputeMemoryFnv1a64(tile.payload->data(),tile.payload->size()))!=tile.content)
    {error="PCG tile payload is unavailable or its digest is invalid";return false;}
    Reader r{*tile.payload,4};
    VansPcgInstanceTileRecords decoded;
    if(tile.payload->compare(0,4,"PCGF")==0)
        ReadFixedGrass(r,tile,decoded);
    else
    {
        if(tile.payload->compare(0,4,"PCGT")!=0) throw std::runtime_error("Unknown PCG instance block kind");
        const auto f=r.U32(),a=r.U32(),e=r.U32();
        if(f!=tile.fixedCount || a!=tile.addedCount || e!=tile.editCount || std::uint64_t(f)+a+e>MaximumRecords ||
            (std::uint64_t(f)+a)*48+std::uint64_t(e)*64>r.bytes.size()-r.cursor)
            throw std::runtime_error("PCG tile counts do not match its directory or payload");
        decoded.fixed.resize(f);decoded.added.resize(a);decoded.edits.resize(e);
        for(auto* list:{&decoded.fixed,&decoded.added})for(auto& value:*list){value.id=r.Text();value.variant=r.Text();ReadTransform(r,value);}
        for(auto& value:decoded.edits){value.target=r.Text();value.kind=VansPcgOverrideKind(r.U32());ReadTransform(r,value);value.variant=r.Text();r.Floats(value.anchor);}
    }
    if(r.cursor!=r.bytes.size()){error="PCG tile has trailing data";return false;}
    if(!ValidateRecords(key,decoded,error))return false;
    if(!(Influence(key,decoded)==tile.influence)){error="PCG tile influence does not match its records";return false;}
    records=std::move(decoded);return true;
}
catch(const std::exception& e){error=e.what();return false;}
bool BindPcgInstanceTiles(VansPcgInstanceTiles& tiles,const VansPcgInstanceTiles& published,std::string& error)
{
    for(auto& item:tiles)
    {
        if(item.second.payload)continue;
        const auto old=published.find(item.first);
        if(old==published.end() || old->second.content!=item.second.content || old->second.fixedCount!=item.second.fixedCount ||
            old->second.addedCount!=item.second.addedCount || old->second.editCount!=item.second.editCount ||
            !(old->second.influence==item.second.influence) || !old->second.payload)
        {error="PCG tile changes require the instance authoring transaction";return false;}
        item.second.payload=old->second.payload;
    }
    return true;
}
std::uint64_t PcgAuthoredInstanceCount(const VansPcgInstanceTiles& tiles,bool added)
{std::uint64_t n=0;for(const auto& item:tiles)n+=added?item.second.addedCount:item.second.fixedCount;return n;}
namespace
{
using ContainerKey=std::pair<std::int64_t,std::int64_t>;
ContainerKey ContainerFor(const VansPcgInstanceTileKey& key)
{
    const auto divide=[](std::int64_t v){auto q=v/4;if(v<0 && v%4)--q;return q;};
    return {divide(key.x),divide(key.z)};
}
}
void InvalidateChangedPcgContainers(VansPcgRecipeAsset& recipe,const VansPcgRecipeAsset& previous)
{
    std::map<ContainerKey,std::set<std::string>> before,after;
    for(const auto& r:previous.regions)for(const auto& l:r.layers)for(const auto& item:l.instanceTiles)before[ContainerFor(item.first)].insert(item.second.content);
    for(const auto& r:recipe.regions)for(const auto& l:r.layers)for(const auto& item:l.instanceTiles)after[ContainerFor(item.first)].insert(item.second.content);
    for(auto& r:recipe.regions)for(auto& l:r.layers)for(auto& item:l.instanceTiles)
        if(before[ContainerFor(item.first)]!=after[ContainerFor(item.first)])item.second.container.clear();
}
bool PackPcgInstanceTiles(VansPcgRecipeAsset& recipe,std::vector<VansPcgTileContainer>& containers,bool rebuildAll,std::string& error)
try
{
    std::map<ContainerKey,std::vector<VansPcgInstanceTile*>> groups;
    for(auto& region:recipe.regions)for(auto& layer:region.layers)for(auto& item:layer.instanceTiles)groups[ContainerFor(item.first)].push_back(&item.second);
    containers.clear();
    for(const auto& group:groups)
    {
        const auto& tiles=group.second;
        if(!rebuildAll && std::all_of(tiles.begin(),tiles.end(),[](const auto* tile){return !tile->container.empty();}))continue;
        std::map<std::string,std::shared_ptr<const std::string>> blocks;
        for(const auto* tile:tiles)
        {
            if(!tile->payload){error="PCG container rebuild requires its published tile payloads";return false;}
            const auto inserted=blocks.emplace(tile->content,tile->payload);
            if(!inserted.second && *inserted.first->second!=*tile->payload){error="PCG tile content digest collision";return false;}
        }
        Writer writer;writer.bytes="PCGC";writer.U32(std::uint32_t(blocks.size()));
        for(const auto& block:blocks){writer.Text(block.first);writer.U32(std::uint32_t(block.second->size()));writer.bytes+=*block.second;}
        if(writer.bytes.size()>MaximumTileBytes){error="PCG tile container exceeds its byte budget";return false;}
        const auto content=VansPcgPointGenerator::PointIdText(ComputeMemoryFnv1a64(writer.bytes.data(),writer.bytes.size()));
        for(auto* tile:tiles)tile->container=content;
        containers.push_back({content,std::make_shared<const std::string>(std::move(writer.bytes))});
    }
    return true;
}
catch(const std::exception& e){error=e.what();return false;}
bool ReadPcgTileContainer(const std::string& bytes,const std::string& content,
    std::map<std::string,std::shared_ptr<const std::string>>& payloads,std::string& error)
try
{
    if(bytes.size()<8 || bytes.size()>MaximumTileBytes || bytes.compare(0,4,"PCGC")!=0 ||
        VansPcgPointGenerator::PointIdText(ComputeMemoryFnv1a64(bytes.data(),bytes.size()))!=content)
    {error="PCG tile container is truncated or has an invalid digest";return false;}
    Reader reader{bytes,4};const auto count=reader.U32();
    if(count>65536){error="PCG container block count exceeds its budget";return false;}
    std::map<std::string,std::shared_ptr<const std::string>> decoded;
    for(std::uint32_t i=0;i<count;++i)
    {
        const auto id=reader.Text();const auto size=reader.U32();
        if(size>bytes.size()-reader.cursor){error="PCG container block exceeds its byte range";return false;}
        auto data=std::make_shared<const std::string>(bytes.substr(reader.cursor,size));reader.cursor+=size;
        if(!decoded.emplace(id,std::move(data)).second){error="PCG container has duplicate blocks";return false;}
    }
    if(reader.cursor!=bytes.size()){error="PCG container has trailing data";return false;}
    payloads=std::move(decoded);return true;
}
catch(const std::exception& e){error=e.what();return false;}
}
