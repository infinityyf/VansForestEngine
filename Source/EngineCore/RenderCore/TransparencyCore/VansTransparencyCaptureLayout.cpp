#include "VansTransparencyCaptureLayout.h"
#include "../../Util/VansProfiler.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <algorithm>
#include <functional>
#include <numeric>
#include <array>
#include <type_traits>

namespace VansGraphics
{
    namespace
    {
        // 超过 GPU 32 位统计范围时保留拒绝哨兵，由同一空间规划继续细分。
        constexpr std::uint64_t CaptureCountOverflow = std::uint64_t(UINT32_MAX) + 1u;
        struct CaptureCoverageMeasure
        {
            std::uint32_t maximum = 0, queryMaximum = 0;
            std::uint64_t records = 0, protectedRecords = 0;
        std::uint32_t activeTiles=0u;
        };
        std::uint64_t BoundedCaptureProduct(std::uint64_t pixels, std::uint32_t primitives)
        {
            return primitives && pixels > UINT32_MAX / primitives ? CaptureCountOverflow : pixels * primitives;
        }
        CaptureCoverageMeasure MeasureCaptureCoverage(const std::vector<VansTransparencyCaptureFootprint>& footprints,
            const std::vector<std::size_t>& indices, const VansTransparencyCaptureWindow& region)
        {
            struct Event { std::uint32_t y, x0, x1, primitives; std::int64_t delta; bool query; };
            struct Node
            {
                std::int64_t maximum = 0, lazy = 0, queryMaximum = 0, queryLazy = 0;
                std::array<std::int64_t, 3> cover{};
                std::array<std::uint64_t, 3> length{};
            };
            CaptureCoverageMeasure result;
            std::vector<Event> events;
            std::vector<std::uint32_t> coordinates;
            events.reserve(indices.size() * 2u);
            coordinates.reserve(indices.size() * 2u);
            for (const auto index : indices)
            {
                const auto& f = footprints[index];
                const auto x0 = std::max(f.x, region.x), y0 = std::max(f.y, region.y);
                const auto x1 = std::min(f.x + f.width, region.x + region.width);
                const auto y1 = std::min(f.y + f.height, region.y + region.height);
                if (x0 >= x1 || y0 >= y1) continue;
                const auto count = BoundedCaptureProduct(std::uint64_t(x1 - x0) * (y1 - y0), f.primitiveCount);
                result.records = std::min(CaptureCountOverflow, result.records + count);
                coordinates.push_back(x0); coordinates.push_back(x1);
                events.push_back({y0, x0, x1, f.primitiveCount, f.primitiveCount, f.radianceQueries});
                events.push_back({y1, x0, x1, f.primitiveCount, -std::int64_t(f.primitiveCount), f.radianceQueries});
            }
            if (events.empty()) return result;
            // 密集的小整数视口直接累积行差分，避免逐三角形排序和树遍历。
            // 两种扫描计算同一离散矩形积分；大视口/稀疏输入仍使用坐标压缩树，
            // 因而临时内存和工作量不会随任意作者视口面积无界增长。
            const auto pixels = std::uint64_t(region.width) * region.height;
            if (region.width <= 65536u && region.height <= 65536u &&
                pixels <= std::min<std::uint64_t>(8u << 20u, std::uint64_t(indices.size()) * 32u + 4096u) &&
                events.size() < UINT32_MAX)
            {
                VANS_PROFILE_SCOPE("Transparency::CoverageRasterSweep", Vans::ProfileCategory::RenderPrepare);
                constexpr auto empty = UINT32_MAX;
                std::vector<std::uint32_t> heads(region.height + 1u, empty), next(events.size());
                unsigned layers = 1u;
                bool hasQuery = false;
                for (std::uint32_t i = 0u; i < events.size(); ++i)
                {
                    const auto& event = events[i];
                    const auto y = event.y - region.y;
                    next[i] = heads[y]; heads[y] = i;
                    layers = std::max(layers, std::min(3u, event.primitives));
                    hasQuery |= event.query;
                }
                struct Difference
                {
                    std::int64_t primitives = 0, query = 0;
                    std::array<std::int64_t, 3> cover{};
                };
                std::vector<Difference> differences(std::size_t(region.width) + 1u);
                std::uint64_t guaranteedFront = 0u;
                const auto sweep = [&](auto layerTag, auto queryTag)
                {
                    constexpr auto layerCount = decltype(layerTag)::value;
                    constexpr auto query = decltype(queryTag)::value;
                    for (std::uint32_t y = 0u; y < region.height; ++y)
                    {
                        for (auto i = heads[y]; i != empty; i = next[i])
                        {
                            const auto& event = events[i];
                            auto& left = differences[event.x0 - region.x];
                            auto& right = differences[event.x1 - region.x];
                            left.primitives += event.delta; right.primitives -= event.delta;
                            if constexpr (query) if (event.query)
                            { left.query += event.delta; right.query -= event.delta; }
                            for (unsigned layer = 0u; layer < layerCount; ++layer)
                                if (event.primitives > layer)
                                {
                                    const auto delta = event.delta > 0 ? 1 : -1;
                                    left.cover[layer] += delta; right.cover[layer] -= delta;
                                }
                        }
                        Difference density;
                        for (std::uint32_t x = 0u; x < region.width; ++x)
                        {
                            const auto& difference = differences[x];
                            density.primitives += difference.primitives;
                            result.maximum = std::max(result.maximum, static_cast<std::uint32_t>(density.primitives));
                            if constexpr (query)
                            {
                                density.query += difference.query;
                                result.queryMaximum = std::max(result.queryMaximum, static_cast<std::uint32_t>(density.query));
                            }
                            for (unsigned layer = 0u; layer < layerCount; ++layer)
                            {
                                density.cover[layer] += difference.cover[layer];
                                guaranteedFront += density.cover[layer] > 0 ? 1u : 0u;
                            }
                        }
                    }
                };
                const auto selectLayers = [&](auto queryTag)
                {
                    if (layers == 1u) sweep(std::integral_constant<unsigned, 1u>{}, queryTag);
                    else if (layers == 2u) sweep(std::integral_constant<unsigned, 2u>{}, queryTag);
                    else sweep(std::integral_constant<unsigned, 3u>{}, queryTag);
                };
                if (hasQuery) selectLayers(std::true_type{}); else selectLayers(std::false_type{});
                result.protectedRecords = result.records == CaptureCountOverflow ? CaptureCountOverflow : result.records - guaranteedFront;
                return result;
            }
            std::sort(coordinates.begin(), coordinates.end());
            coordinates.erase(std::unique(coordinates.begin(), coordinates.end()), coordinates.end());
            std::sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.y < b.y; });
            const auto leaves = coordinates.size() - 1u;
            std::vector<Node> nodes(leaves * 4u + 4u);
            const auto add = [&](const auto& self, std::size_t node, std::size_t begin, std::size_t end,
                std::size_t left, std::size_t right, const Event& event) -> void
            {
                auto& value = nodes[node];
                if (left <= begin && end <= right)
                {
                    value.lazy += event.delta;
                    if (event.query) value.queryLazy += event.delta;
                    for (std::size_t layer = 0; layer < value.cover.size(); ++layer)
                        if (event.primitives > layer) value.cover[layer] += event.delta > 0 ? 1 : -1;
                }
                else
                {
                    const auto middle = begin + (end - begin) / 2u;
                    if (left < middle) self(self, node * 2u, begin, middle, left, right, event);
                    if (right > middle) self(self, node * 2u + 1u, middle, end, left, right, event);
                }
                const bool leaf = end - begin == 1u;
                value.maximum = value.lazy + (leaf ? 0 : std::max(nodes[node * 2u].maximum, nodes[node * 2u + 1u].maximum));
                value.queryMaximum = value.queryLazy + (leaf ? 0 : std::max(nodes[node * 2u].queryMaximum, nodes[node * 2u + 1u].queryMaximum));
                for (std::size_t layer = 0; layer < value.cover.size(); ++layer)
                    value.length[layer] = value.cover[layer] > 0 ? std::uint64_t(coordinates[end]) - coordinates[begin] :
                        leaf ? 0u : nodes[node * 2u].length[layer] + nodes[node * 2u + 1u].length[layer];
            };
            std::uint64_t guaranteedFront = 0u;
            for (std::size_t i = 0; i < events.size();)
            {
                const auto y = events[i].y;
                do
                {
                    const auto& event = events[i++];
                    const auto left = std::lower_bound(coordinates.begin(), coordinates.end(), event.x0) - coordinates.begin();
                    const auto right = std::lower_bound(coordinates.begin(), coordinates.end(), event.x1) - coordinates.begin();
                    add(add, 1u, 0u, leaves, static_cast<std::size_t>(left), static_cast<std::size_t>(right), event);
                } while (i < events.size() && events[i].y == y);
                result.maximum = std::max(result.maximum, static_cast<std::uint32_t>(nodes[1].maximum));
                result.queryMaximum = std::max(result.queryMaximum, static_cast<std::uint32_t>(nodes[1].queryMaximum));
                if (i < events.size())
                    for (const auto length : nodes[1].length) guaranteedFront += length * (std::uint64_t(events[i].y) - y);
            }
            // 每个像素 max_f(min(n_f,3)) <= min(sum_f(n_f),3)。
            // 用三个覆盖并集减掉这部分 Front 下界，余量仍覆盖全部 protected 记录。
            result.protectedRecords = result.records == CaptureCountOverflow ? CaptureCountOverflow : result.records - guaranteedFront;
            return result;
        }
    }

    // 矩形边界将视图划为计数恒定的单元，同一个不可变 CPU 索引服务准入和全部重放窗口。
    // 索引不持有 Scene/GPU 数据，坐标乘积过大时仍使用有界的稀疏扫描。
    class VansTransparencyCoverageIndex
    {
        struct Maximum { std::uint32_t primitives=0u,query=0u; };
        static constexpr std::uint32_t BlockSize=8u;
        std::vector<std::uint32_t> m_X,m_Y,m_XCell,m_YCell;
        std::vector<std::uint64_t> m_Records,m_Front;
        std::vector<Maximum> m_Cells,m_Blocks;
        std::uint32_t m_Columns=0u,m_Rows=0u,m_BlockColumns=0u;

        std::uint64_t Integral(const std::vector<std::uint64_t>& prefix,
            std::uint32_t x,std::uint32_t y) const
        {
            const auto column=m_XCell[x],row=m_YCell[y];
            const auto stride=std::size_t(m_Columns)+1u,index=std::size_t(row)*stride+column;
            const auto dx=std::uint64_t(x-m_X[column]),dy=std::uint64_t(y-m_Y[row]);
            const auto base=prefix[index];
            auto result=base;
            if(dx) result+=(prefix[index+1u]-base)/(m_X[column+1u]-m_X[column])*dx;
            if(dy) result+=(prefix[index+stride]-base)/(m_Y[row+1u]-m_Y[row])*dy;
            if(dx && dy)
            {
                const auto cellArea=std::uint64_t(m_X[column+1u]-m_X[column])*(m_Y[row+1u]-m_Y[row]);
                const auto integral=(prefix[index+stride+1u]-prefix[index+stride])-(prefix[index+1u]-base);
                result+=integral/cellArea*dx*dy;
            }
            return result;
        }

    public:
        static std::shared_ptr<const VansTransparencyCoverageIndex> Build(
            const std::vector<VansTransparencyCaptureFootprint>& footprints,std::uint32_t width,std::uint32_t height)
        {
            if(footprints.size()<4096u || width>65536u || height>65536u ||
                std::uint64_t(width)*height>(8u<<20u)) return {};
            VANS_PROFILE_SCOPE("Transparency::CoverageIndex", Vans::ProfileCategory::RenderPrepare);
            std::vector<bool> xEdges(std::size_t(width)+1u),yEdges(std::size_t(height)+1u);
            xEdges[0]=xEdges[width]=yEdges[0]=yEdges[height]=true;
            for(const auto& f:footprints)
            { xEdges[f.x]=xEdges[f.x+f.width]=true;yEdges[f.y]=yEdges[f.y+f.height]=true; }
            auto result=std::make_shared<VansTransparencyCoverageIndex>();
            for(std::uint32_t x=0u;x<=width;++x) if(xEdges[x]) result->m_X.push_back(x);
            for(std::uint32_t y=0u;y<=height;++y) if(yEdges[y]) result->m_Y.push_back(y);
            const auto columns=result->m_X.size()-1u,rows=result->m_Y.size()-1u;
            if(columns*rows>(1u<<20u)) return {};
            result->m_Columns=static_cast<std::uint32_t>(columns);result->m_Rows=static_cast<std::uint32_t>(rows);
            result->m_XCell.resize(std::size_t(width)+1u);result->m_YCell.resize(std::size_t(height)+1u);
            for(std::uint32_t x=0u,cell=0u;x<=width;++x)
            { if(cell<columns && x==result->m_X[cell+1u]) ++cell;result->m_XCell[x]=cell; }
            for(std::uint32_t y=0u,cell=0u;y<=height;++y)
            { if(cell<rows && y==result->m_Y[cell+1u]) ++cell;result->m_YCell[y]=cell; }
            struct Difference
            {
                std::int64_t primitives=0,query=0;
                std::array<std::int64_t,3u> cover{};
                void Add(const Difference& other,std::int64_t sign)
                {
                    primitives+=other.primitives*sign;query+=other.query*sign;
                    for(std::size_t i=0u;i<cover.size();++i) cover[i]+=other.cover[i]*sign;
                }
            };
            const auto stride=columns+1u;
            std::vector<Difference> differences(stride*(rows+1u));
            for(const auto& f:footprints)
            {
                const auto x0=result->m_XCell[f.x],x1=result->m_XCell[f.x+f.width];
                const auto y0=result->m_YCell[f.y],y1=result->m_YCell[f.y+f.height];
                Difference value;value.primitives=f.primitiveCount;value.query=f.radianceQueries ? f.primitiveCount : 0u;
                for(std::size_t layer=0u;layer<value.cover.size();++layer) value.cover[layer]=f.primitiveCount>layer ? 1 : 0;
                differences[y0*stride+x0].Add(value,1);differences[y0*stride+x1].Add(value,-1);
                differences[y1*stride+x0].Add(value,-1);differences[y1*stride+x1].Add(value,1);
            }
            result->m_Records.resize(differences.size());result->m_Front.resize(differences.size());
            result->m_Cells.resize(columns*rows);
            result->m_BlockColumns=static_cast<std::uint32_t>((columns+BlockSize-1u)/BlockSize);
            result->m_Blocks.resize(result->m_BlockColumns*((rows+BlockSize-1u)/BlockSize));
            for(std::size_t y=0u;y<rows;++y)
            {
                std::uint64_t rowRecords=0u,rowFront=0u;
                for(std::size_t x=0u;x<columns;++x)
                {
                    auto& density=differences[y*stride+x];
                    if(x) density.Add(differences[y*stride+x-1u],1);
                    if(y) density.Add(differences[(y-1u)*stride+x],1);
                    if(x && y) density.Add(differences[(y-1u)*stride+x-1u],-1);
                    const auto area=std::uint64_t(result->m_X[x+1u]-result->m_X[x])*(result->m_Y[y+1u]-result->m_Y[y]);
                    std::uint64_t front=0u;for(const auto value:density.cover) front+=value>0 ? 1u : 0u;
                    rowRecords+=std::uint64_t(density.primitives)*area;rowFront+=front*area;
                    const auto target=(y+1u)*stride+x+1u;
                    result->m_Records[target]=result->m_Records[y*stride+x+1u]+rowRecords;
                    result->m_Front[target]=result->m_Front[y*stride+x+1u]+rowFront;
                    auto& cell=result->m_Cells[y*columns+x];
                    cell={static_cast<std::uint32_t>(density.primitives),static_cast<std::uint32_t>(density.query)};
                    auto& block=result->m_Blocks[(y/BlockSize)*result->m_BlockColumns+x/BlockSize];
                    block.primitives=std::max(block.primitives,cell.primitives);block.query=std::max(block.query,cell.query);
                }
            }
            return result;
        }

        CaptureCoverageMeasure Measure(const VansTransparencyCaptureWindow& region) const
        {
            CaptureCoverageMeasure result;
            if(!region.width || !region.height) return result;
            const auto x0=region.x,y0=region.y,x1=region.x+region.width,y1=region.y+region.height;
            const auto integral=[&](const auto& prefix)
            { return (Integral(prefix,x1,y1)-Integral(prefix,x0,y1))-
                (Integral(prefix,x1,y0)-Integral(prefix,x0,y0)); };
            const auto records=integral(m_Records),front=integral(m_Front);
            result.records=std::min(CaptureCountOverflow,records);
            result.protectedRecords=result.records==CaptureCountOverflow ? CaptureCountOverflow : records-front;
            const auto left=m_XCell[x0],top=m_YCell[y0];
            const auto right=m_XCell[x1]+(m_X[m_XCell[x1]]!=x1 ? 1u : 0u);
            const auto bottom=m_YCell[y1]+(m_Y[m_YCell[y1]]!=y1 ? 1u : 0u);
            for(auto by=top/BlockSize;by<=(bottom-1u)/BlockSize;++by)
                for(auto bx=left/BlockSize;bx<=(right-1u)/BlockSize;++bx)
                {
                    const auto blockX=bx*BlockSize,blockY=by*BlockSize;
                    const auto endX=std::min(m_Columns,blockX+BlockSize),endY=std::min(m_Rows,blockY+BlockSize);
                    if(left<=blockX && top<=blockY && right>=endX && bottom>=endY)
                    {
                        const auto& value=m_Blocks[by*m_BlockColumns+bx];
                        result.maximum=std::max(result.maximum,value.primitives);result.queryMaximum=std::max(result.queryMaximum,value.query);
                    }
                    else for(auto y=std::max(top,blockY);y<std::min(bottom,endY);++y)
                        for(auto x=std::max(left,blockX);x<std::min(right,endX);++x)
                        {
                            const auto& value=m_Cells[std::size_t(y)*m_Columns+x];
                            result.maximum=std::max(result.maximum,value.primitives);result.queryMaximum=std::max(result.queryMaximum,value.query);
                        }
                }
            return result;
        }
    };

    bool VansTransparencyDepthKey::operator==(const VansTransparencyDepthKey& other) const
    {
        return orderedDepth == other.orderedDepth && stableToken == other.stableToken;
    }

    bool VansTransparencyDepthKey::operator<(const VansTransparencyDepthKey& other) const
    {
        return orderedDepth < other.orderedDepth ||
            (orderedDepth == other.orderedDepth && stableToken < other.stableToken);
    }

    std::optional<VansTransparencyMeasurementLayout> VansBuildTransparencyMeasurementLayout(
        std::uint32_t width,std::uint32_t height,std::uint64_t maximumStorageBufferRange,
        std::uint64_t budgetBytes,std::string& error)
    {
        error.clear();
        constexpr std::uint64_t tile=VANS_TRANSPARENCY_TILE_SIZE;
        const auto columns=(std::uint64_t(width)+tile-1u)/tile;
        const auto rows=(std::uint64_t(height)+tile-1u)/tile;
        const auto tiles=columns*rows;
        if(!width || !height || tiles>UINT32_MAX/(tile*tile))
        {error="Transparency measurement extent exceeds its checked pixel address domain";return std::nullopt;}
        const auto pixels=tiles*tile*tile;
        const auto stats=std::uint64_t(VANS_TRANSPARENCY_METADATA_HEADER_WORDS)+tiles;
        const auto counts=stats+VANS_TRANSPARENCY_METADATA_STATS_WORDS,query=counts+pixels;
        const auto identity=query+tiles,indirect=identity+4u;
        const auto admission=indirect+3u;
        const auto activeTileMaskWords=(tiles+31u)/32u;
        const auto metadataWords=admission+VANS_TRANSPARENCY_ADMISSION_WORDS+tiles+
            VANS_TRANSPARENCY_BUDGET_DEPTH_BANDS*VANS_TRANSPARENCY_BUDGET_BAND_WORDS+1u+activeTileMaskWords;
        const auto metadata=metadataWords*4u;
        const auto readback=(VANS_TRANSPARENCY_METADATA_HEADER_WORDS+4u+VANS_TRANSPARENCY_METADATA_STATS_WORDS+pixels+2u*tiles)*4u;
        if(metadataWords>UINT32_MAX || metadata>maximumStorageBufferRange || metadata>budgetBytes)
        { error="Transparency measurement extent, storage range or GPU scratch budget is invalid";return std::nullopt; }
        return VansTransparencyMeasurementLayout{static_cast<std::uint32_t>(columns),static_cast<std::uint32_t>(tiles),
            static_cast<std::uint32_t>(pixels),static_cast<std::uint32_t>(stats),static_cast<std::uint32_t>(counts),
            static_cast<std::uint32_t>(query),static_cast<std::uint32_t>(identity),static_cast<std::uint32_t>(indirect),
            static_cast<std::uint32_t>(admission),
            metadata,readback,metadata};
    }

    // 只持有活动 tile 的紧凑计数；完整 tile 汇总/积分服务窗口查询，不扫描全屏空白像素。
    class VansTransparencyMeasuredCoverage
    {
        struct Tile {std::uint64_t records=0u,front=0u;std::uint32_t maximum=0u,query=0u,page=VANS_TRANSPARENCY_EMPTY_KEY;};
        std::uint32_t m_Width=0u,m_Height=0u,m_Columns=0u,m_Rows=0u;
        std::vector<std::uint32_t> m_Counts;
        std::vector<Tile> m_Tiles;
        std::vector<std::uint64_t> m_Records,m_Front;
        VansTransparencyCaptureWindow m_Coverage{};
    public:
        static std::shared_ptr<const VansTransparencyMeasuredCoverage> Build(VansTransparencyCaptureMeasurement input,
            std::uint32_t primitives,std::string& error)
        {
            constexpr auto tile=VANS_TRANSPARENCY_TILE_SIZE;
            const auto columns=(std::uint64_t(input.width)+tile-1u)/tile,rows=(std::uint64_t(input.height)+tile-1u)/tile;
            if(!input.width || !input.height || columns*rows!=input.queryTileCounts.size() ||
                input.activeTiles.size()>columns*rows || std::uint64_t(input.activeTiles.size())*tile*tile!=input.pixelCounts.size())
            {error="Transparency measurement does not match its complete pixel/tile extent";return {};}
            auto result=std::make_shared<VansTransparencyMeasuredCoverage>();
            result->m_Width=input.width;result->m_Height=input.height;result->m_Columns=static_cast<std::uint32_t>(columns);
            result->m_Rows=static_cast<std::uint32_t>(rows);result->m_Counts=std::move(input.pixelCounts);
            result->m_Tiles.resize(static_cast<std::size_t>(columns*rows));
            auto x0=input.width,y0=input.height,x1=0u,y1=0u;
            for(std::size_t page=0u;page<input.activeTiles.size();++page)
            {
                const auto index=input.activeTiles[page];
                if(index>=result->m_Tiles.size() || (page && index<=input.activeTiles[page-1u]))
                {error="Transparency active measurement tiles are out of range or not unique/ordered";return {};}
                auto& value=result->m_Tiles[index];value.page=static_cast<std::uint32_t>(page);
                const auto tx=index%result->m_Columns,ty=index/result->m_Columns;
                for(std::uint32_t local=0u;local<tile*tile;++local)
                {
                    const auto count=result->m_Counts[page*tile*tile+local];
                    if(count>primitives){error="Transparency measured pixel exceeds the frozen primitive identity domain";return {};}
                    if(count && (tx*tile+local%tile>=input.width || ty*tile+local/tile>=input.height))
                    {error="Transparency measurement wrote outside its logical extent";return {};}
                    value.records+=count;value.front+=std::min(count,VANS_TRANSPARENCY_FRONT_LAYER_COUNT);value.maximum=std::max(value.maximum,count);
                }
                if(!value.maximum){error="Transparency activity flag published an empty tile";return {};}
                x0=std::min(x0,tx*tile);y0=std::min(y0,ty*tile);
                x1=std::max(x1,std::min(input.width,(tx+1u)*tile));y1=std::max(y1,std::min(input.height,(ty+1u)*tile));
            }
            const auto stride=static_cast<std::size_t>(columns+1u);
            result->m_Records.resize(stride*(rows+1u));result->m_Front.resize(stride*(rows+1u));
            for(std::size_t y=0u;y<rows;++y)
            {
                std::uint64_t records=0u,front=0u;
                for(std::size_t x=0u;x<columns;++x)
                {
                    auto& value=result->m_Tiles[y*columns+x];value.query=input.queryTileCounts[y*columns+x];
                    if(value.query>value.records){error="Transparency Query measurement exceeds its same-tile surface count";return {};}
                    records+=value.records;front+=value.front;
                    result->m_Records[(y+1u)*stride+x+1u]=result->m_Records[y*stride+x+1u]+records;
                    result->m_Front[(y+1u)*stride+x+1u]=result->m_Front[y*stride+x+1u]+front;
                }
            }
            if(x1>x0 && y1>y0)
            {
                x0=x0/tile*tile;y0=y0/tile*tile;
                x1=std::min(input.width,static_cast<std::uint32_t>((std::uint64_t(x1)+tile-1u)/tile*tile));
                y1=std::min(input.height,static_cast<std::uint32_t>((std::uint64_t(y1)+tile-1u)/tile*tile));
                result->m_Coverage={x0,y0,x1-x0,y1-y0};
            }
            return result;
        }
        VansTransparencyCaptureWindow Coverage() const{return m_Coverage;}
        std::optional<VansTransparencyWindowPages> WindowPages(const VansTransparencyCaptureWindow& region,
            std::uint32_t activeTileCapacity,std::string& error) const
        {
            if(!region.width || !region.height || region.x>=m_Width || region.y>=m_Height ||
                region.width>m_Width-region.x || region.height>m_Height-region.y)
            {error="Measured Capture window exceeds its frozen extent";return std::nullopt;}
            constexpr std::uint32_t tile=VANS_TRANSPARENCY_TILE_SIZE;
            VansTransparencyWindowPages result;result.pages.assign(m_Tiles.size(),VANS_TRANSPARENCY_EMPTY_KEY);
            const auto x1=region.x+region.width,y1=region.y+region.height;
            for(auto ty=region.y/tile;ty<=(y1-1u)/tile;++ty)for(auto tx=region.x/tile;tx<=(x1-1u)/tile;++tx)
            {
                const auto& source=m_Tiles[std::size_t(ty)*m_Columns+tx];
                if(!source.maximum)continue;
                const auto left = std::max(region.x, tx * tile);
                const auto top = std::max(region.y, ty * tile);
                const auto right = std::min(x1, (tx + 1u) * tile);
                const auto bottom = std::min(y1, (ty + 1u) * tile);
                auto records = source.records;
                if (left != tx * tile || top != ty * tile ||
                    right != std::min(m_Width, (tx + 1u) * tile) || bottom != std::min(m_Height, (ty + 1u) * tile))
                {
                    records = 0u;
                    const auto base = std::size_t(source.page) * tile * tile;
                    for (auto y = top; y < bottom; ++y)
                        for (auto x = left; x < right; ++x)
                            records += m_Counts[base + (y % tile) * tile + x % tile];
                }
                if (!records) continue;
                if(result.activeTiles.size()>=activeTileCapacity)
                {error="Measured window exceeds its admitted active tile capacity";return std::nullopt;}
                const auto index=ty*m_Columns+tx;result.pages[index]=static_cast<std::uint32_t>(result.activeTiles.size());
                result.activeTiles.push_back(index);
                result.records += records;
            }
            return result;
        }
        std::uint64_t QueryRecords() const{std::uint64_t result=0u;for(const auto& value:m_Tiles)result+=value.query;return result;}
        std::vector<std::uint32_t> SuffixPages() const
        {
            std::vector<std::uint32_t> result(m_Tiles.size(),VANS_TRANSPARENCY_EMPTY_KEY);std::uint32_t pages=0u;
            for(std::size_t i=0u;i<m_Tiles.size();++i)if(m_Tiles[i].maximum)result[i]=pages++;
            return result;
        }
        CaptureCoverageMeasure Measure(const VansTransparencyCaptureWindow& region) const
        {
            CaptureCoverageMeasure result;
            if(!region.width || !region.height)return result;
            constexpr std::uint32_t tile=VANS_TRANSPARENCY_TILE_SIZE;
            const auto x1=region.x+region.width,y1=region.y+region.height;
            const auto left=(region.x+tile-1u)/tile,top=(region.y+tile-1u)/tile;
            const auto right=x1/tile,bottom=y1/tile;
            const auto stride=std::size_t(m_Columns)+1u;
            const auto integral=[&](const auto& prefix)
            {return (prefix[std::size_t(bottom)*stride+right]-prefix[std::size_t(top)*stride+right])-
                (prefix[std::size_t(bottom)*stride+left]-prefix[std::size_t(top)*stride+left]);};
            std::uint64_t records=0u,front=0u;
            if(right>left && bottom>top){records=integral(m_Records);front=integral(m_Front);}
            for(auto ty=region.y/tile;ty<=(y1-1u)/tile;++ty)for(auto tx=region.x/tile;tx<=(x1-1u)/tile;++tx)
            {
                const auto& value=m_Tiles[std::size_t(ty)*m_Columns+tx];
                if(!value.maximum)continue;
                if(tx>=left && tx<right && ty>=top && ty<bottom)
                {
                    result.maximum=std::max(result.maximum,value.maximum);
                    result.activeTiles+=value.maximum!=0u;
                }
                else
                {
                    bool occupied=false;
                    for(auto y=std::max(region.y,ty*tile);y<std::min(y1,(ty+1u)*tile);++y)
                        for(auto x=std::max(region.x,tx*tile);x<std::min(x1,(tx+1u)*tile);++x)
                        {const auto count=m_Counts[std::size_t(value.page)*tile*tile+(y%tile)*tile+x%tile];records+=count;front+=std::min(count,VANS_TRANSPARENCY_FRONT_LAYER_COUNT);result.maximum=std::max(result.maximum,count);occupied|=count!=0u;}
                    result.activeTiles+=occupied;
                }
                result.queryMaximum=std::max(result.queryMaximum,value.query);
            }
            result.records=std::min(records,CaptureCountOverflow);
            result.protectedRecords=std::min(records-front,CaptureCountOverflow);
            return result;
        }
    };

    std::optional<VansTransparencyDepthKey> VansMakeTransparencyDepthKey(
        float deviceDepth, std::uint32_t stableToken)
    {
        if (!std::isfinite(deviceDepth) || deviceDepth < 0.0f || deviceDepth > 1.0f ||
            stableToken == VANS_TRANSPARENCY_EMPTY_KEY) return std::nullopt;
        // -0.0 与 +0.0 是同一深度，必须使用同一无符号排序编码。
        if (deviceDepth == 0.0f) deviceDepth = 0.0f;
        VansTransparencyDepthKey result;
        std::memcpy(&result.orderedDepth, &deviceDepth, sizeof(deviceDepth));
        result.stableToken = stableToken;
        return result;
    }

    std::optional<VansTransparencyCaptureLayout> VansBuildTransparencyCaptureLayout(
        std::uint32_t width, std::uint32_t height,
        std::uint32_t activeTileCapacity, std::uint32_t protectedRecordCapacity,
        std::uint32_t frameSlotCount, std::uint64_t maximumStorageBufferRange,
        std::uint64_t captureBudgetBytes, std::string& error, bool depthPeeling, VansTransparencyQueryCapacity queries,
        bool residentQueries)
    {
        error.clear();
        if (width == 0 || height == 0 || frameSlotCount == 0 || maximumStorageBufferRange == 0)
        {
            error = "Transparency capture requires a nonzero extent, frame-slot count, and storage range";
            return std::nullopt;
        }
        VansTransparencyCaptureLayout result;
        constexpr std::uint64_t tile = VANS_TRANSPARENCY_TILE_SIZE;
        const std::uint64_t tilesX = (std::uint64_t(width) + tile - 1u) / tile;
        const std::uint64_t tilesY = (std::uint64_t(height) + tile - 1u) / tile;
        result.tileCount = tilesX * tilesY;
        if (result.tileCount > std::numeric_limits<std::uint32_t>::max() ||
            activeTileCapacity > result.tileCount ||
            (activeTileCapacity == 0 && protectedRecordCapacity != 0) ||
            (depthPeeling && protectedRecordCapacity != 0))
        {
            error = "Transparency capture tile indices or active/protected capacities are invalid";
            return std::nullopt;
        }
        // 空视图不分配页表、记录或扩展池；背景仍经同一 Resolve 入口。
        if (activeTileCapacity == 0) return result;
        result.activePixelCapacity = std::uint64_t(activeTileCapacity) * tile * tile;
        const std::uint64_t frontCount = result.activePixelCapacity * VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
        if (frontCount + protectedRecordCapacity > std::numeric_limits<std::uint32_t>::max() ||
            result.tileCount + activeTileCapacity + VANS_TRANSPARENCY_METADATA_HEADER_WORDS + VANS_TRANSPARENCY_METADATA_STATS_WORDS >
                std::numeric_limits<std::uint32_t>::max())
        {
            error = "Transparency capture front-key indices exceed the shader address range";
            return std::nullopt;
        }
        result.tilePageTableBytes = result.tileCount * sizeof(std::uint32_t);
        result.activeTileListBytes = std::uint64_t(activeTileCapacity) * sizeof(std::uint32_t);
        result.frontKeyBytes = frontCount * sizeof(VansTransparencyDepthKey);
        result.frontRecordBytes = frontCount * sizeof(VansTransparencySurfaceRecordGPU);
        result.protectedKeyBytes = std::uint64_t(protectedRecordCapacity) * sizeof(VansTransparencyDepthKey);
        result.protectedRecordBytes = std::uint64_t(protectedRecordCapacity) * sizeof(VansTransparencySurfaceRecordGPU);
        result.protectedCountOffsetWords = VANS_TRANSPARENCY_METADATA_HEADER_WORDS + result.tileCount + activeTileCapacity + VANS_TRANSPARENCY_METADATA_STATS_WORDS;
        result.scanScratchOffsetWords = result.protectedCountOffsetWords + result.activePixelCapacity * 3u;
        for (auto count = result.activePixelCapacity; count > VANS_TRANSPARENCY_SCAN_GROUP_SIZE;)
        {
            count = (count + VANS_TRANSPARENCY_SCAN_GROUP_SIZE - 1u) / VANS_TRANSPARENCY_SCAN_GROUP_SIZE;
            result.scanScratchWordCount += count;
        }
        auto metadataWords = result.scanScratchOffsetWords + result.scanScratchWordCount;
        if (depthPeeling)
        {
            result.peelCursorOffsetWords = metadataWords;
            result.peelCursorWordCount = result.activePixelCapacity * VANS_TRANSPARENCY_PEEL_CURSOR_WORDS;
            metadataWords += result.peelCursorWordCount;
        }
        result.resolveStateOffsetWords = metadataWords;
        result.resolveStateWordCount = result.activePixelCapacity * VANS_TRANSPARENCY_RESOLVE_STATE_WORDS;
        metadataWords += result.resolveStateWordCount;
        if (queries.viewMediaPrefixes)
        {
            // 每个实际记录的 FP32 相机前缀和单条云射线 scratch；仍计入原 Metadata 池。
            result.mediaPrefixOffsetWords = metadataWords;
            metadataWords += (frontCount + protectedRecordCapacity) * VANS_TRANSPARENCY_MEDIA_QUERY_WORDS;
        }
        if ((queries.suffixTileCapacity == 0u) != (queries.maximumQueryPrimitives == 0u) ||
            (!queries.suffixTileCapacity && queries.maximumSuffixRecords) ||
            queries.suffixTileCapacity > result.tileCount)
        { error = "Transparency query capacities do not describe a valid sparse view"; return std::nullopt; }
        if (queries.suffixTileCapacity && !residentQueries &&
            (!queries.maximumSuffixRecords || queries.maximumSuffixRecords>UINT32_MAX))
        { error = "Transparency suffix node reservation is empty or exceeds the query address range"; return std::nullopt; }
        if (residentQueries && (!queries.suffixTileCapacity || depthPeeling))
        { error = "Resident query storage requires complete non-peeling records"; return std::nullopt; }
        result.residentQueries = residentQueries;
        if (queries.suffixTileCapacity)
        {
            // 紧邻 payload 的前一个字是单次 Capture 的游标，随窗口/剥离轮清零。
            ++metadataWords;
            result.captureMetadataBytes = metadataWords * sizeof(std::uint32_t);
            result.queryPayloadOffsetWords = metadataWords;
            const auto queryCapacity = std::min({frontCount + protectedRecordCapacity,
                result.activePixelCapacity * queries.maximumQueryPrimitives,queries.maximumQueryRecords});
            result.queryPayloadWordCount = queryCapacity * VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS;
            metadataWords += result.queryPayloadWordCount;
            result.suffixPixelCapacity = residentQueries ? result.activePixelCapacity : std::uint64_t(queries.suffixTileCapacity) * tile * tile;
            if (!residentQueries)
            {
                metadataWords += VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS;
                result.suffixPageTableOffsetWords = metadataWords;
                metadataWords += result.tileCount;
                result.suffixHeadOffsetWords=metadataWords;
                result.suffixHeadWordCount=result.suffixPixelCapacity*VANS_TRANSPARENCY_SUFFIX_HEAD_WORDS;
                metadataWords+=result.suffixHeadWordCount;
            }
            result.suffixOffsetWords = metadataWords;
            result.suffixEntryCount = residentQueries ? result.suffixPixelCapacity : queries.maximumSuffixRecords;
            metadataWords += result.suffixEntryCount * VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS;
        }
        else result.captureMetadataBytes = metadataWords * sizeof(std::uint32_t);
        
        // One current descriptor contract, including disabled Rain. The region
        // survives window/peel clears and aliases the existing Metadata buffer.
        metadataWords = (metadataWords + 63u) & ~std::uint64_t(63u);
        result.rainParametersOffsetWords = metadataWords;
        metadataWords += VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS;
        if (queries.rainKernelSources)
        {
            const auto viewPixels = std::uint64_t(width) * height;
            result.rainPrefixOffsetWords = metadataWords;
            metadataWords += (frontCount + protectedRecordCapacity) * VANS_TRANSPARENCY_RAIN_PREFIX_WORDS;
            result.rainStreakKeyOffset=(result.frontKeyBytes+result.protectedKeyBytes)/sizeof(VansTransparencyDepthKey);
            result.rainStreakKeyBytes=viewPixels*VANS_TRANSPARENCY_RAIN_STREAK_KEY_PAIRS*sizeof(VansTransparencyDepthKey);
            result.rainHeadOffsetWords = metadataWords;
            metadataWords += viewPixels;
            result.rainStateOffsetWords = metadataWords;
            metadataWords += VANS_TRANSPARENCY_RAIN_SOURCE_STATE_WORDS;
            result.rainNodeOffsetWords = metadataWords;
            result.rainInverseNodeCapacity = result.activePixelCapacity * queries.rainKernelSources;
            const auto inverseWords = result.rainInverseNodeCapacity * VANS_TRANSPARENCY_RAIN_INVERSE_NODE_WORDS;
            const auto otherBytes = result.frontKeyBytes + result.protectedKeyBytes + result.rainStreakKeyBytes + result.frontRecordBytes + result.protectedRecordBytes;
            const auto availableWords = otherBytes <= captureBudgetBytes ?
                std::min(maximumStorageBufferRange / 4u, (captureBudgetBytes - otherBytes) / 4u) : 0u;
            const auto tailWords=queries.viewMediaPrefixes ? VANS_TRANSPARENCY_MEDIA_STATUS_WORDS : 0u;
            const auto maximumWords=availableWords>=tailWords ? availableWords-tailWords : 0u;
            if (metadataWords > maximumWords || inverseWords > maximumWords-metadataWords)
            { error = "Rain DOF source and bounded inverse-kernel workspace exceed the current all-slot budget"; return std::nullopt; }
            const auto scratchWords = std::max(inverseWords,
                std::min(viewPixels * VANS_TRANSPARENCY_RAIN_SPLASH_NODE_WORDS, maximumWords-metadataWords));
            result.rainNodeCapacity = scratchWords / VANS_TRANSPARENCY_RAIN_SPLASH_NODE_WORDS;
            result.rainScratchWordCount=scratchWords;
            metadataWords += scratchWords;
        }
        if (queries.viewMediaPrefixes)
        {
            result.mediaStatusOffsetWords=metadataWords;
            metadataWords+=VANS_TRANSPARENCY_MEDIA_STATUS_WORDS;
        }
        
        if (metadataWords > std::numeric_limits<std::uint32_t>::max())
        {
            error = "Transparency capture metadata indices exceed the shader address range";
            return std::nullopt;
        }
        result.metadataBytes = metadataWords * sizeof(std::uint32_t);
        result.keyBytes = result.frontKeyBytes + result.protectedKeyBytes + result.rainStreakKeyBytes;
        result.recordBytes = result.frontRecordBytes + result.protectedRecordBytes;
        for (std::uint64_t bytes : {result.metadataBytes, result.keyBytes, result.recordBytes})
        {
            if (bytes > maximumStorageBufferRange ||
                bytes > std::numeric_limits<std::uint64_t>::max() - result.workspaceBytes)
            {
                error = "Transparency capture exceeds an individual storage range or byte-address range";
                return std::nullopt;
            }
            result.workspaceBytes += bytes;
        }
        if (result.workspaceBytes > captureBudgetBytes)
        {
            error = "Transparency workspace exceeds the complete budget (workspaceRequired=" +
                std::to_string(result.workspaceBytes) + ", frameSlots=" + std::to_string(frameSlotCount) +
                ", totalBudget=" + std::to_string(captureBudgetBytes) + ")";
            return std::nullopt;
        }
        return result;
    }

    std::optional<VansTransparencyCaptureRequest> VansChooseBoundedTransparencyWorkspace(
        const VansTransparencyCaptureWorkload& workload, std::uint32_t slots,
        std::uint64_t range, std::uint64_t budget, std::string& error)
    {
        constexpr std::uint64_t tile = VANS_TRANSPARENCY_TILE_SIZE;
        const auto width = workload.Width(), height = workload.Height();
        const auto tileCount = ((width + tile - 1u) / tile) * ((height + tile - 1u) / tile);
        const bool residentQueries = workload.RequiresRadianceQueries();
        VansTransparencyQueryCapacity queries{};
        queries.viewMediaPrefixes = workload.QueryCapacity().viewMediaPrefixes;
        queries.rainKernelSources = workload.QueryCapacity().rainKernelSources;
        if (residentQueries)
        {
            queries.suffixTileCapacity = 1u;
            queries.maximumQueryPrimitives = UINT32_MAX;
        }
        std::optional<VansTransparencyCaptureRequest> best;
        std::uint64_t lower = 1u;
        std::uint64_t upper = std::min<std::uint64_t>(tileCount, UINT32_MAX / (tile * tile * 4u));
        while (lower <= upper)
        {
            const auto pages = static_cast<std::uint32_t>(lower + (upper - lower) / 2u);
            const auto protectedRecords = static_cast<std::uint32_t>(pages * tile * tile);
            const auto layout = VansBuildTransparencyCaptureLayout(width, height, pages, protectedRecords,
                slots, range, budget, error, false, queries, residentQueries);
            if (layout)
            {
                best = VansTransparencyCaptureRequest{width, height, pages, protectedRecords,
                    slots, budget, false, queries, residentQueries};
                lower = std::uint64_t(pages) + 1u;
            }
            else upper = std::uint64_t(pages) - 1u;
        }
        if (best) error.clear();
        return best;
    }

    std::optional<std::vector<VansTransparencyCaptureWindow>> VansBuildTransparencyCaptureWindows(
        std::uint32_t width, std::uint32_t height, std::uint32_t activeTileCapacity,
        std::uint32_t protectedRecordCapacity, std::uint32_t primitiveCount,
        std::uint32_t maximumBatchCount, std::string& error)
    {
        error.clear();
        if (!width || !height || !activeTileCapacity || !maximumBatchCount)
        {
            error = "Transparency batching requires a nonzero extent, page capacity and batch limit";
            return std::nullopt;
        }
        constexpr std::uint64_t tile = VANS_TRANSPARENCY_TILE_SIZE;
        const auto columns = (std::uint64_t(width) + tile - 1u) / tile;
        const auto rows = (std::uint64_t(height) + tile - 1u) / tile;
        if (columns * rows > UINT32_MAX || activeTileCapacity > columns * rows)
        {
            error = "Transparency batching tile range is invalid";
            return std::nullopt;
        }
        const auto deeper = primitiveCount > VANS_TRANSPARENCY_FRONT_LAYER_COUNT
            ? primitiveCount - VANS_TRANSPARENCY_FRONT_LAYER_COUNT : 0u;
        if (deeper > protectedRecordCapacity)
        {
            error = "Transparency capture cannot retain the primitive bound of even one pixel; increase captureBudgetMiB";
            return std::nullopt;
        }
        const auto pixels = deeper ? std::uint64_t(protectedRecordCapacity) / deeper : UINT64_MAX;
        if (columns * rows <= activeTileCapacity && std::uint64_t(width) * height <= pixels)
            return std::vector<VansTransparencyCaptureWindow>{{0u, 0u, width, height}};
        const auto tileCapacity = std::min(std::uint64_t(activeTileCapacity), pixels / (tile * tile));
        std::vector<VansTransparencyCaptureWindow> result;
        const auto append = [&](std::uint64_t x, std::uint64_t y, std::uint64_t w, std::uint64_t h)
        {
            if (result.size() == maximumBatchCount) return false;
            result.push_back({static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y),
                static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)});
            return true;
        };
        bool admitted = true;
        if (tileCapacity)
        {
            // Full rows when possible; otherwise horizontal tile strips. Rectangles
            // never overlap, including partial tiles at the right and bottom edges.
            const auto batchColumns = std::min(columns, tileCapacity);
            const auto batchRows = std::max(std::uint64_t(1), tileCapacity / columns);
            for (std::uint64_t y = 0; admitted && y < height; y += batchRows * tile)
                for (std::uint64_t x = 0; admitted && x < width; x += batchColumns * tile)
                    admitted = append(x, y, std::min(batchColumns * tile, std::uint64_t(width) - x),
                        std::min(batchRows * tile, std::uint64_t(height) - y));
        }
        else
        {
            // A deep tile may exceed the protected pool, while a smaller pixel
            // rectangle still fits. Keep each such rectangle inside one tile.
            const auto batchWidth = std::min(tile, pixels);
            const auto batchHeight = std::min(tile, pixels / batchWidth);
            for (std::uint64_t ty = 0; admitted && ty < height; ty += tile)
                for (std::uint64_t tx = 0; admitted && tx < width; tx += tile)
                    for (std::uint64_t y = ty; admitted && y < std::min(ty + tile, std::uint64_t(height)); y += batchHeight)
                        for (std::uint64_t x = tx; admitted && x < std::min(tx + tile, std::uint64_t(width)); x += batchWidth)
                            admitted = append(x, y,
                                std::min(batchWidth, std::min(tx + tile, std::uint64_t(width)) - x),
                                std::min(batchHeight, std::min(ty + tile, std::uint64_t(height)) - y));
        }
        if (!admitted)
        {
            error = "Transparency capture exceeds the bounded spatial batch count; increase captureBudgetMiB or reduce overlapping geometry";
            return std::nullopt;
        }
        return result;
    }


    std::optional<VansTransparencyCaptureWorkload> VansTransparencyCaptureWorkload::Build(
        std::uint32_t width, std::uint32_t height, std::vector<VansTransparencyCaptureFootprint> footprints,
        std::string& error, bool viewMediaPrefixes, bool hairMediaLighting, std::uint32_t rainKernelSources,
        const VansTransparencyCaptureWorkload* previous,std::uint64_t producerMotionBytesPerSlot)
    {
        VANS_PROFILE_SCOPE("Transparency::CoverageBounds", Vans::ProfileCategory::RenderPrepare);
        error.clear();
        constexpr std::uint64_t tile = VANS_TRANSPARENCY_TILE_SIZE;
        if (!width || !height || ((std::uint64_t(width)+tile-1u)/tile)*((std::uint64_t(height)+tile-1u)/tile) > UINT32_MAX)
        { error = "Transparency workload has an invalid view"; return std::nullopt; }
        VansTransparencyCaptureWorkload result;
        result.m_QueryCapacity.viewMediaPrefixes = viewMediaPrefixes;
        if (rainKernelSources != 0u && rainKernelSources != 1u && rainKernelSources != VANS_TRANSPARENCY_RAIN_KERNEL_SOURCES)
        { error="Rain kernel must be disabled, identity, or the current 65-source DOF kernel";return std::nullopt; }
        result.m_QueryCapacity.rainKernelSources = rainKernelSources;
        if (hairMediaLighting && !viewMediaPrefixes)
        { error="Hair media lighting requires the actual media prefix query pool";return std::nullopt; }
        result.m_HairMediaLighting=hairMediaLighting;
        result.m_ProducerMotionBytesPerSlot=producerMotionBytesPerSlot;
        result.m_Width = width; result.m_Height = height;
        std::uint64_t total = 0u;
        std::vector<std::uint32_t> firstPrimitives;
        firstPrimitives.reserve(footprints.size());
        for (const auto& footprint : footprints)
        {
            const auto firstPrimitive=static_cast<std::uint32_t>(total);
            const bool clipped = !footprint.x && !footprint.y && !footprint.width && !footprint.height;
            if (!footprint.primitiveCount || (!clipped && (!footprint.width || !footprint.height ||
                footprint.x >= width || footprint.y >= height ||
                footprint.width > width-footprint.x || footprint.height > height-footprint.y)) ||
                (total += footprint.primitiveCount) > UINT32_MAX)
            { error = "Transparency footprint or global primitive identity range is invalid"; return std::nullopt; }
            if (!clipped) firstPrimitives.push_back(firstPrimitive);
        }
        result.m_PrimitiveCount = static_cast<std::uint32_t>(total);
        footprints.erase(std::remove_if(footprints.begin(),footprints.end(),
            [](const auto& footprint){return !footprint.width;}),footprints.end());
        // 只复用当前原始输入逐字段相同的派生证明；任何相机覆盖/查询输入变化仍重新构建。
        if (previous && !previous->m_MeasuredCoverage && previous->m_Width == width && previous->m_Height == height && previous->m_PrimitiveCount == total &&
            previous->m_Footprints == footprints && previous->m_QueryCapacity.viewMediaPrefixes == viewMediaPrefixes &&
            previous->m_FootprintFirstPrimitives == firstPrimitives &&
            previous->m_HairMediaLighting == hairMediaLighting && previous->m_QueryCapacity.rainKernelSources == rainKernelSources)
        {
            result=*previous;result.m_ProducerMotionBytesPerSlot=producerMotionBytesPerSlot;
            return result;
        }
        result.m_Footprints = std::move(footprints);
        result.m_FootprintFirstPrimitives = std::move(firstPrimitives);
        result.m_CoverageIndex=VansTransparencyCoverageIndex::Build(result.m_Footprints,width,height);
        CaptureCoverageMeasure measure;
        if(result.m_CoverageIndex) measure=result.m_CoverageIndex->Measure({0u,0u,width,height});
        else
        {
            std::vector<std::size_t> indices(result.m_Footprints.size());
            std::iota(indices.begin(),indices.end(),0u);
            measure=MeasureCaptureCoverage(result.m_Footprints,indices,{0u,0u,width,height});
        }
        result.m_MaximumPixelPrimitiveCount = measure.maximum;
        result.m_QueryCapacity.maximumQueryPrimitives = measure.queryMaximum;
        result.m_RecordCountUpperBound = measure.records;
        result.m_ProtectedRecordCountUpperBound = measure.protectedRecords;
        if (result.m_QueryCapacity.maximumQueryPrimitives)
        {
            result.m_QueryCapacity.maximumSuffixRecords=measure.records;
            const auto columns = (std::uint64_t(width)+tile-1u)/tile;
            const auto rows = (std::uint64_t(height)+tile-1u)/tile;
            const auto stride = columns+1u;
            std::vector<std::int64_t> difference(static_cast<std::size_t>(stride*(rows+1u)));
            for (const auto& f : result.m_Footprints)
            {
                const auto x0=f.x/tile,y0=f.y/tile;
                const auto x1=(std::uint64_t(f.x)+f.width+tile-1u)/tile,y1=(std::uint64_t(f.y)+f.height+tile-1u)/tile;
                ++difference[y0*stride+x0]; --difference[y0*stride+x1];
                --difference[y1*stride+x0]; ++difference[y1*stride+x1];
            }
            result.m_SuffixPages.assign(static_cast<std::size_t>(columns*rows),VANS_TRANSPARENCY_EMPTY_KEY);
            for (std::uint64_t y=0u;y<rows;++y)
                for (std::uint64_t x=0u;x<columns;++x)
                {
                    auto& count=difference[y*stride+x];
                    if (x) count+=difference[y*stride+x-1u];
                    if (y) count+=difference[(y-1u)*stride+x];
                    if (x && y) count-=difference[(y-1u)*stride+x-1u];
                    if (count>0) result.m_SuffixPages[y*columns+x]=result.m_QueryCapacity.suffixTileCapacity++;
                }
        }
        return result;
    }

    std::optional<VansTransparencyCaptureWorkload> VansTransparencyCaptureWorkload::WithMeasurement(
        VansTransparencyCaptureMeasurement measurement,std::uint64_t frameNumber,std::uint32_t frameSlot,std::string& error) const
    {
        error.clear();
        if(!frameNumber || measurement.frameNumber!=frameNumber || measurement.frameSlot!=frameSlot ||
            measurement.width!=m_Width || measurement.height!=m_Height || measurement.primitiveCount!=m_PrimitiveCount)
        {error="Transparency measurement is not the current frozen frame/slot/extent";return std::nullopt;}
        auto measured=VansTransparencyMeasuredCoverage::Build(std::move(measurement),m_PrimitiveCount,error);
        if(!measured)return std::nullopt;
        auto result=*this;result.m_CoverageIndex.reset();result.m_MeasuredCoverage=std::move(measured);
        result.m_SuffixPages.clear();
        const auto values=result.m_MeasuredCoverage->Measure({0u,0u,m_Width,m_Height});
        result.m_MaximumPixelPrimitiveCount=values.maximum;result.m_RecordCountUpperBound=values.records;
        result.m_ProtectedRecordCountUpperBound=values.protectedRecords;
        result.m_QueryCapacity.maximumQueryRecords=result.m_MeasuredCoverage->QueryRecords();
        // 冻结提交中的 Query 可能被深度/Alpha 全部裁掉；只有同帧实际 Query 才有查询消费者。
        if(result.m_QueryCapacity.maximumQueryRecords)
        {
            // 查询能力可来自任意 producer，实测计数不依赖 CPU 材质枚举。
            result.m_QueryCapacity.maximumQueryPrimitives=values.maximum;
            result.m_QueryCapacity.suffixTileCapacity=values.activeTiles;
            result.m_QueryCapacity.maximumSuffixRecords=values.records;
        }
        else
        {
            result.m_QueryCapacity.suffixTileCapacity=0u;
            result.m_QueryCapacity.maximumSuffixRecords=0u;result.m_QueryCapacity.maximumQueryPrimitives=0u;
        }
        return result;
    }

    std::vector<std::uint32_t> VansTransparencyCaptureWorkload::SuffixPages() const
    {
        if (m_MeasuredCoverage && RequiresRadianceQueries())
            return m_MeasuredCoverage->SuffixPages();
        return m_SuffixPages;
    }

    std::optional<VansTransparencyWindowPages> VansTransparencyCaptureWorkload::MeasuredWindowPages(
        const VansTransparencyCaptureWindow& region,std::uint32_t activeTileCapacity,std::string& error) const
    {
        error.clear();
        if(!m_MeasuredCoverage){error="Capture window has no same-frame measurement";return std::nullopt;}
        return m_MeasuredCoverage->WindowPages(region,activeTileCapacity,error);
    }

    std::uint32_t VansTransparencyCaptureWorkload::ActiveTileCount(const VansTransparencyCaptureWindow& region) const
    {
        if(!region.width || !region.height || region.x>=m_Width || region.y>=m_Height ||
            region.width>m_Width-region.x || region.height>m_Height-region.y)return 0u;
        if(m_MeasuredCoverage)return m_MeasuredCoverage->Measure(region).activeTiles;
        constexpr std::uint64_t tile=VANS_TRANSPARENCY_TILE_SIZE;
        return static_cast<std::uint32_t>(((std::uint64_t(region.x)+region.width-1u)/tile-region.x/tile+1u)*
            ((std::uint64_t(region.y)+region.height-1u)/tile-region.y/tile+1u));
    }

    VansTransparencyCaptureWindow VansTransparencyCaptureWorkload::Coverage() const
    {
        if(m_MeasuredCoverage)return m_MeasuredCoverage->Coverage();
        if (m_Footprints.empty()) return {};
        std::uint32_t x0=m_Width,y0=m_Height,x1=0u,y1=0u;
        for (const auto& f : m_Footprints)
        { x0=std::min(x0,f.x); y0=std::min(y0,f.y); x1=std::max(x1,f.x+f.width); y1=std::max(y1,f.y+f.height); }
        constexpr std::uint64_t tile = VANS_TRANSPARENCY_TILE_SIZE;
        x0 = static_cast<std::uint32_t>((x0 / tile) * tile);
        y0 = static_cast<std::uint32_t>((y0 / tile) * tile);
        x1 = static_cast<std::uint32_t>(std::min<std::uint64_t>(m_Width, ((std::uint64_t(x1) + tile - 1u) / tile) * tile));
        y1 = static_cast<std::uint32_t>(std::min<std::uint64_t>(m_Height, ((std::uint64_t(y1) + tile - 1u) / tile) * tile));
        return {x0,y0,x1-x0,y1-y0};
    }
    bool VansTransparencyCaptureWorkload::operator==(const VansTransparencyCaptureWorkload& other) const
    { return m_Width==other.m_Width && m_Height==other.m_Height && m_PrimitiveCount==other.m_PrimitiveCount && m_Footprints==other.m_Footprints && m_FootprintFirstPrimitives==other.m_FootprintFirstPrimitives && m_QueryCapacity==other.m_QueryCapacity && m_HairMediaLighting==other.m_HairMediaLighting && m_ProducerMotionBytesPerSlot==other.m_ProducerMotionBytesPerSlot && m_MeasuredCoverage==other.m_MeasuredCoverage; }

    std::optional<VansTransparencyCaptureWindow> VansTransparencyCaptureWorkload::PrimitiveCoverage(
        std::uint32_t firstPrimitive, std::uint32_t primitiveCount) const
    {
        if (!primitiveCount || firstPrimitive>=m_PrimitiveCount || primitiveCount>m_PrimitiveCount-firstPrimitive)
            return std::nullopt;
        const auto end=std::uint64_t(firstPrimitive)+primitiveCount;
        auto found=std::upper_bound(m_FootprintFirstPrimitives.begin(),m_FootprintFirstPrimitives.end(),firstPrimitive);
        if (found!=m_FootprintFirstPrimitives.begin()) --found;
        VansTransparencyCaptureWindow result{};
        for (auto index=static_cast<std::size_t>(found-m_FootprintFirstPrimitives.begin());
            index<m_Footprints.size() && m_FootprintFirstPrimitives[index]<end;++index)
        {
            const auto& f=m_Footprints[index];
            if (std::uint64_t(m_FootprintFirstPrimitives[index])+f.primitiveCount<=firstPrimitive) continue;
            if (!result.width) result={f.x,f.y,f.width,f.height};
            else
            {
                const auto x0=std::min(result.x,f.x),y0=std::min(result.y,f.y);
                const auto x1=std::max(result.x+result.width,f.x+f.width),y1=std::max(result.y+result.height,f.y+f.height);
                result={x0,y0,x1-x0,y1-y0};
            }
        }
        return result;
    }

}
