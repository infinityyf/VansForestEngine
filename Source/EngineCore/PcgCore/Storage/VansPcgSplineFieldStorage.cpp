#include "VansPcgSplineFieldStorage.h"
#include <algorithm>
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../Serialization/VansPcgSplineAssetCodec.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../Util/VansFileFingerprint.h"
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <cmath>

namespace Vans
{
namespace
{
constexpr std::size_t MaxBytes=512u*1024u*1024u;
struct Writer
{
    std::string bytes;
    template<class T> void Value(const T& value)
    {static_assert(std::is_trivially_copyable_v<T>);bytes.append(reinterpret_cast<const char*>(&value),sizeof(T));}
    void Text(const std::string& text){Value(std::uint32_t(text.size()));bytes.append(text);}
    template<class T> void Array(const std::vector<T>& values)
    {
        static_assert(std::is_trivially_copyable_v<T>);Value(std::uint32_t(values.size()));
        if(!values.empty())bytes.append(reinterpret_cast<const char*>(values.data()),values.size()*sizeof(T));
    }
};
struct Reader
{
    const std::string& bytes;std::size_t cursor=0;
    void Require(std::size_t size){if(size>bytes.size()-cursor)throw std::runtime_error("Truncated spline cache.");}
    template<class T> T Value()
    {static_assert(std::is_trivially_copyable_v<T>);Require(sizeof(T));T value;std::memcpy(&value,bytes.data()+cursor,sizeof(T));cursor+=sizeof(T);return value;}
    std::uint32_t Count(std::size_t maximum){const auto count=Value<std::uint32_t>();if(count>maximum)throw std::runtime_error("Spline cache exceeds its data budget.");return count;}
    std::string Text(){const auto count=Count(4096);Require(count);auto result=bytes.substr(cursor,count);cursor+=count;return result;}
    template<class T> std::vector<T> Array(std::size_t maximum)
    {
        const auto count=Count(maximum);Require(std::size_t(count)*sizeof(T));std::vector<T> values(count);
        if(count)std::memcpy(values.data(),bytes.data()+cursor,std::size_t(count)*sizeof(T));cursor+=std::size_t(count)*sizeof(T);return values;
    }
};
}
const char* VansPcgSplineFieldStorage::CompilerFingerprint(){return VANS_PCG_SPLINE_COMPILER_FINGERPRINT;}
std::filesystem::path VansPcgSplineFieldStorage::CachePath(const std::filesystem::path& root,VansAssetGuid guid)
{return VansDerivedArtifactLayout::PcgSplineRegenerableCache(root,guid).path;}

bool VansPcgSplineFieldStorage::Save(const std::filesystem::path& path,const VansPcgSplineFieldSnapshot& field,std::string& error)
{
    if(!field.effectiveTerrain){error="Cannot bake an incomplete field.";return false;}
    Writer w;w.Text("ForestSplineFields");w.Text(CompilerFingerprint());w.Text(field.terrainGuid.ToString());
    w.Value(field.sourceFingerprint);w.Value(field.terrainFingerprint);w.Value(field.worldSize);w.Value(field.texelSize);w.Value(field.resolution);
    w.Array(field.effectiveTerrain->heights);
    w.Value(std::uint32_t(field.tiles.size()));
    for(const auto& [key,pointer]:field.tiles)
    {
        const auto& t=*pointer;w.Value(key);w.Value(t.fingerprint);w.Value(t.terrainShapeFingerprint);w.Array(t.heights);w.Array(t.velocities);w.Array(t.coverage);w.Array(t.vegetationExclusion);w.Array(t.riverProperties);
        w.Array(t.waterBlend);
        w.Value(t.minimumWaterHeight);w.Value(t.maximumWaterHeight);w.Value(t.minimumRiverWidth);w.Value(t.maximumHeightConflict);w.Value(std::uint8_t(t.hasRiver));
    }
    w.Value(std::uint32_t(field.surfaces.size()));
    for(const auto& [id,surface]:field.surfaces){w.Text(id);w.Text(surface->material.ToString());w.Text(surface->roadDecalMaterial.IsValid()?surface->roadDecalMaterial.ToString():std::string{});w.Value(std::uint32_t(surface->mode));w.Value(surface->projectedDepth);w.Value(surface->decalSortPriority);w.Value(surface->fingerprint);w.Array(surface->vertices);w.Array(surface->indices);}
    w.Value(std::uint32_t(field.warnings.size()));for(const auto& warning:field.warnings)w.Text(warning);
    w.Array(field.uncoveredBankPoints);
    w.Value(ComputeMemoryFnv1a64(w.bytes.data(),w.bytes.size()));
    if(w.bytes.size()>MaxBytes){error="Spline bake exceeds the 512 MiB storage budget.";return false;}
    VansScopedIOContext scope(VansIODomain::Derived,"Pcg.BakeSplineFields");
    return VansFileStorage::WriteAtomicBytes(path,w.bytes,error);
}

std::shared_ptr<const VansPcgSplineFieldSnapshot> VansPcgSplineFieldStorage::Load(const std::filesystem::path& path,
    const VansPcgSplineAsset& source,std::shared_ptr<const VansTerrainAsset> base,std::string& error)
{
    error.clear();
    if (!base) { error = "Spline cache requires a base terrain."; return {}; }
    VansScopedIOContext scope(VansIODomain::Derived, "Pcg.LoadSplineFields");
    std::string bytes;
    if (!VansFileStorage::ReadAllBytes(path, bytes, error, MaxBytes)) return {};
    if (bytes.size() < sizeof(std::uint64_t)) { error = "Spline cache checksum is missing."; return {}; }
    try
    {
        std::uint64_t digest;std::memcpy(&digest,bytes.data()+bytes.size()-sizeof(digest),sizeof(digest));
        if(ComputeMemoryFnv1a64(bytes.data(),bytes.size()-sizeof(digest))!=digest)throw std::runtime_error("Spline cache checksum mismatch.");
        Reader r{bytes};
        if(r.Text()!="ForestSplineFields" || r.Text()!=CompilerFingerprint())throw std::runtime_error("Spline compiler content changed; rebake required.");
        auto field=std::make_shared<VansPcgSplineFieldSnapshot>();
        if(!VansAssetGuid::TryParse(r.Text(),field->terrainGuid)||field->terrainGuid!=source.terrain)throw std::runtime_error("Spline cache terrain mismatch.");
        field->sourceFingerprint=r.Value<std::uint64_t>();field->terrainFingerprint=r.Value<std::uint64_t>();
        if(field->sourceFingerprint!=VansPcgSplineAssetCodec::ContentHash(source)||field->terrainFingerprint!=HashTerrainAssetContent(*base))
            throw std::runtime_error("Spline source or base terrain changed; rebake required.");
        field->worldSize=r.Value<float>();field->texelSize=r.Value<float>();field->resolution=r.Value<std::uint32_t>();
        if(field->resolution<2||field->resolution>16384||field->worldSize!=base->settings.terrainSize||
            field->texelSize!=field->worldSize/field->resolution)throw std::runtime_error("Invalid spline field mapping.");
        auto terrain=std::make_shared<VansTerrainAsset>(*base);terrain->heights=r.Array<std::uint16_t>(base->heights.size());
        if(terrain->heights.size()!=base->heights.size())throw std::runtime_error("Invalid baked terrain size.");
        field->effectiveTerrain=terrain;
        field->hasVegetationExclusion=std::any_of(source.splines.begin(),source.splines.end(),[](const auto& s){return s.kind!=VansPcgSplineKind::Decal && s.enabled && s.points.size()>=2 && s.excludeVegetation;});
        const auto pixels=std::size_t(VANS_SPLINE_TILE_EXTENT)*VANS_SPLINE_TILE_EXTENT;
        const auto tileCount=r.Count(VANS_SPLINE_MAX_ATLAS_PAGES);
        const auto axisTiles=(field->resolution+VANS_SPLINE_TILE_SIZE-1)/VANS_SPLINE_TILE_SIZE;
        for(std::uint32_t i=0;i<tileCount;++i)
        {
            auto t=std::make_shared<VansPcgSplineFieldTile>();const auto key=r.Value<std::uint64_t>();
            t->x=std::uint32_t(key);t->z=std::uint32_t(key>>32);t->fingerprint=r.Value<std::uint64_t>();t->terrainShapeFingerprint=r.Value<std::uint64_t>();
            if(t->x>=axisTiles||t->z>=axisTiles||field->tiles.count(key))throw std::runtime_error("Invalid baked tile identity.");
            t->heights=r.Array<glm::vec2>(pixels);t->velocities=r.Array<glm::vec2>(pixels);t->coverage=r.Array<glm::vec4>(pixels);t->vegetationExclusion=r.Array<float>(pixels);t->riverProperties=r.Array<glm::vec4>(pixels);
            if(t->heights.size()!=pixels||t->velocities.size()!=pixels||t->coverage.size()!=pixels||t->vegetationExclusion.size()!=pixels||t->riverProperties.size()!=pixels)throw std::runtime_error("Invalid baked tile extent.");
            t->waterBlend=r.Array<float>(pixels);
            if(t->waterBlend.size()!=pixels || std::any_of(t->waterBlend.begin(),t->waterBlend.end(),[](float v){return !std::isfinite(v)||v<0||v>1;}))
                throw std::runtime_error("Invalid baked water transition field.");
            t->minimumWaterHeight=r.Value<float>();t->maximumWaterHeight=r.Value<float>();t->minimumRiverWidth=r.Value<float>();t->maximumHeightConflict=r.Value<float>();t->hasRiver=r.Value<std::uint8_t>()!=0;
            field->tiles.emplace(key,std::move(t));field->changedTiles.push_back(key);
        }
        const auto surfaces=r.Count(16384);
        for(std::uint32_t i=0;i<surfaces;++i)
        {
            auto surface=std::make_shared<VansPcgSplineSurface>();surface->splineId=r.Text();
            if(!VansAssetGuid::TryParse(r.Text(),surface->material))throw std::runtime_error("Invalid baked spline surface material.");
            const auto roadDecalMaterial=r.Text();
            if(!roadDecalMaterial.empty() && !VansAssetGuid::TryParse(roadDecalMaterial,surface->roadDecalMaterial))
                throw std::runtime_error("Invalid baked road decal material.");
            const auto mode=r.Value<std::uint32_t>();
            if(mode>std::uint32_t(VansPcgSplineSurfaceMode::MaterialDecal))
                throw std::runtime_error("Invalid baked spline surface mode.");
            surface->mode=VansPcgSplineSurfaceMode(mode);
            surface->projectedDepth=r.Value<float>();
            surface->decalSortPriority=r.Value<int>();
            if(!std::isfinite(surface->projectedDepth)||surface->projectedDepth<0.05f||surface->projectedDepth>100.0f||
                surface->decalSortPriority<-32768||surface->decalSortPriority>32767)
                throw std::runtime_error("Invalid baked spline decal settings.");
            surface->fingerprint=r.Value<std::uint64_t>();surface->vertices=r.Array<VansPcgSplineSurfaceVertex>(524288);surface->indices=r.Array<std::uint32_t>(1572864);
            for(const auto index:surface->indices)if(index>=surface->vertices.size())throw std::runtime_error("Invalid baked spline surface index.");
            if(!field->surfaces.emplace(surface->splineId,surface).second)throw std::runtime_error("Duplicate baked spline surface.");
        }
        const auto warnings=r.Count(4096);for(std::uint32_t i=0;i<warnings;++i)field->warnings.push_back(r.Text());
        field->uncoveredBankPoints=r.Array<glm::vec3>(VANS_SPLINE_MAX_ATLAS_PAGES);
        if(r.cursor+sizeof(digest)!=bytes.size())throw std::runtime_error("Unexpected spline cache payload.");
        return field;
    }
    catch(const std::exception& exception){error=exception.what();return {};}
}
}
