#include "../EngineCore/RenderCore/GICore/VansGIProbeAtlasResidency.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeGeometryCache.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeLayout.h"
#include "../EngineCore/RenderCore/GICore/VansGIScrollingGrid.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeClipmap.h"
#include "../../EngineAssets/Shaders/GI/GIProbeAtlasLayout.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeFrustum.h"
#include "../EngineCore/RenderCore/GeometryCore/VansRenderBoundsIndex.h"
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <cstring>
#include <limits>

namespace
{
    using namespace VansGraphics;
    void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
    void ValidateWorldHierarchy()
    {
        VansGIFixedWorldSettings settings;
        settings.levelCount = 3;
        Check(settings.IsValid() && settings.MaximumProbeSpacing() == 2.0f,"Three-level spacing bound differs from configuration");
        settings.levelCount = 4;
        Check(settings.MaximumProbeSpacing() == 4.0f,"Four-level spacing bound differs from configuration");
        auto overflow=settings;overflow.minProbeSpacing=std::numeric_limits<float>::max();
        Check(!overflow.IsValid(),"Fixed-world hierarchy accepted an infinite derived maximum spacing");
        for (int64_t cell : {-9ll,-3ll,-2ll,-1ll,0ll,1ll,2ll,9ll})
        {
            const auto parent = VansGIWorldProbeKey::ParentCell(cell);
            Check(parent * 2 <= cell && cell < parent * 2 + 2,"Negative world parent key rounded toward zero");
        }
        for (uint32_t level = 0; level < settings.levelCount; ++level)
        {
            const double spacing = std::ldexp(double(settings.minProbeSpacing), int(level));
            VansGIWorldProbeKey key;
            const glm::dvec3 position(-13 * spacing, 0, 7 * spacing);
            Check(VansGIWorldProbeKey::FromPosition(11,position,spacing,settings,key) &&
                key.level == level && key.cell[0] == -13 && key.Position(settings.minProbeSpacing) == position,
                "World key lost signed coordinate, hierarchy or position");
        }
        VansSceneGeometrySnapshot geometry;
        std::string error;
        Check(geometry.opaque.Build({{{-3,0,-3},{3,0,-3},{-3,0,3},{0,1,0},0,true},
            {{3,0,-3},{3,0,3},{-3,0,3},{0,1,0},0,true}},error),error.c_str());
        GIResolvedRegion domain;
        domain.mode = GIProbeRegionMode::Adaptive;
        domain.volumeMin = glm::vec3(-4); domain.volumeSize = glm::vec3(8);
        VansGIProbeLayout hierarchy;
        Check(hierarchy.BuildFixedWorld(domain,settings,geometry,nullptr,11,error),error.c_str());
        Check(!hierarchy.Positions().empty() && hierarchy.WorldKeys().size() == hierarchy.Positions().size(),
            "Precomputed hierarchy has no fixed world identities");
        Check(hierarchy.Stats().acceptedSplits==0 && hierarchy.Stats().finestSpacing==4.0f,
            "Fixed-world flat geometry was forced to the 0.5 m lower bound");
        {
            auto rebound = hierarchy;
            const auto keys = hierarchy.WorldKeys();
            const auto packet = BuildGIProbeLayoutGPUData({domain}, &hierarchy);
            Check(rebound.RebindFixedWorldEpoch(12, error), error.c_str());
            Check(rebound.Positions().data() == hierarchy.Positions().data() &&
                rebound.Nodes().data() == hierarchy.Nodes().data() &&
                rebound.Leaves().data() == hierarchy.Leaves().data() &&
                rebound.Roots().data() == hierarchy.Roots().data() &&
                rebound.ParentCells().data() == hierarchy.ParentCells().data() &&
                rebound.Stencils().data() == hierarchy.Stencils().data(),
                "Rebinding fixed-world identity copied the immutable spatial tables");
            Check(hierarchy.WorldKeys() == keys && rebound.WorldKeys().size() == keys.size(),
                "Rebinding a layout changed another scene's fixed-world identities");
            for (size_t index = 0; index < keys.size(); ++index)
                Check(rebound.WorldKeys()[index].sceneEpoch == 12 && keys[index].sceneEpoch == 11 &&
                    rebound.WorldKeys()[index].cell == keys[index].cell &&
                    rebound.WorldKeys()[index].level == keys[index].level,
                    "Fixed-world reuse retained an old epoch or changed a spatial key");
            const auto reboundPacket=BuildGIProbeLayoutGPUData({domain}, &rebound);
            Check(reboundPacket.state == packet.state && reboundPacket.topology == packet.topology,
                "Rebinding a fixed-world epoch changed shader-visible sampling topology");
            const auto reboundKeys = rebound.WorldKeys();
            Check(!rebound.RebindFixedWorldEpoch(0, error) && !error.empty() && rebound.WorldKeys() == reboundKeys,
                "Invalid fixed-world epoch partially replaced a reusable layout");
            VansGIProbeLayout ordinary;
            GIProbePlacementSettings spatial;
            spatial.minProbeSpacing = settings.minProbeSpacing;
            spatial.maxProbeSpacing = spatial.parentProbeMaxSize = settings.MaximumProbeSpacing();
            Check(ordinary.Build({domain}, spatial, geometry, nullptr, error), error.c_str());
            Check(!ordinary.RebindFixedWorldEpoch(12, error) && !error.empty() && ordinary.WorldKeys().empty(),
                "A non-fixed layout accepted fixed-world identity rebinding");
            std::cout << "[GIProbeLayout] reuse: shared spatial tables, unchanged GPU packet, new isolated epoch and atomic rejection PASS\n";
        }
        {
            auto terrainAndCanopy = domain;
            terrainAndCanopy.volumeSize.y = 24.0f;
            VansRenderBoundsIndex receivers;
            receivers.Build({{0u, MakeRenderBoundsFromLocalAABB({-1,10,-1}, {1,14,1}, glm::mat4(1)), true}});
            VansGIProbeLayout withCanopy;
            Check(withCanopy.BuildFixedWorld(terrainAndCanopy, settings, geometry, nullptr, 11, error, &receivers),
                error.c_str());
            Check(withCanopy.LocateLeaf(0, {0,13,0}) != GIInvalidAddress,
                "A receiver above the terrain surface was omitted from the sparse world layout");
            Check(withCanopy.LocateLeaf(0, {0,19,0}) == GIInvalidAddress &&
                withCanopy.Stats().acceptedSplits == 0 && withCanopy.Stats().finestSpacing == 4.0f,
                "Canopy coverage filled empty air or forced finer probe spacing");
        }
        {
            struct LeftOrigins final : IVansLayoutConstraints
            {
                bool IsPositionValid(glm::vec3 position, float) const override { return position.x < 0.0f; }
                VansGeometrySurfaceMeasure MeasureSurface(glm::vec3, glm::vec3) const override { return {}; }
            } constraints;
            auto pair = domain;
            pair.worldOnly = true;
            pair.volumeMin = {-4, 0, 0};
            pair.volumeSize = {8, 4, 4};
            VansGIProbeLayout neighbor;
            Check(neighbor.BuildFixedWorld(pair, settings, geometry, &constraints, 11, error), error.c_str());
            const uint32_t right = neighbor.LocateNode(0, {1, .1f, 1});
            const uint32_t left = neighbor.LocateNode(0, {-1, .1f, 1});
            Check(right != GIInvalidAddress && left != GIInvalidAddress, "Neighbor fixture lost a surface root");
            const auto& empty = neighbor.Nodes()[right];
            Check(empty.lighting.z > 0 && neighbor.Nodes()[left].lighting.z == 0,
                "Neighbor coverage replaced a cell that already had real probes");
            const auto& original = neighbor.Leaves()[empty.LeafAddress()];
            const auto& backup = neighbor.ParentCells()[empty.lighting.z - 1];
            Check(std::all_of(original.probes.begin(), original.probes.end(),
                [](uint32_t address) { return address == GIInvalidAddress; }) &&
                backup.metadata.w < neighbor.Stencils().size() && neighbor.WorldKeys().size() == 4,
                "Neighbor coverage changed authored addresses or created probe identities");
            for(uint32_t address : backup.probes)
                if(address != GIInvalidAddress)
                    Check(neighbor.Positions()[address].positionAndSpacing.x == -4.0f,
                        "Neighbor coverage did not reuse the adjacent coarse origins");
        }
        std::set<VansGIWorldProbeKey> unique;
        for (size_t index = 0; index < hierarchy.Positions().size(); ++index)
        {
            const auto& position = hierarchy.Positions()[index].positionAndSpacing;
            Check(position.w >= settings.minProbeSpacing && position.w <= settings.MaximumProbeSpacing(),
                "Precomputed spacing exceeded configured hierarchy bounds");
            Check(unique.insert(hierarchy.WorldKeys()[index]).second,"Leaf and parent aliased a fixed world key");
        }
        const auto retained = hierarchy.WorldKeys();
        domain.volumeMin=glm::vec3(-256);domain.volumeSize=glm::vec3(512);
        settings.levelCount=3;
        Check(hierarchy.BuildFixedWorld(domain,settings,geometry,nullptr,12,error),error.c_str());
        Check(hierarchy.FixedRoots().size()<100 && hierarchy.Nodes().size()<10000 && hierarchy.Roots().empty(),
            "Fixed-world hierarchy allocated empty volume roots instead of a sparse directory");
        Check(hierarchy.Stats().acceptedSplits==0 && hierarchy.Stats().finestSpacing==2.0f,
            "Three-level flat geometry ignored the configured 2 m maximum");
        const auto packet=BuildGIProbeLayoutGPUData({domain},&hierarchy);
        Check(packet.state[4].z!=0 && packet.state[4].w>=15,"Fixed-world GPU root directory was not published");
        const auto sparseRetained=hierarchy.WorldKeys();
        settings.levelCount = 0;
        Check(!hierarchy.BuildFixedWorld(domain,settings,geometry,nullptr,13,error) && hierarchy.WorldKeys() == sparseRetained,
            "Invalid fixed-world hierarchy partially replaced published positions");
    }
    void ValidateFixedWorldLayoutCache()
    {
        VansGIFixedWorldLayoutInputs inputs;
        inputs.domain.mode = GIProbeRegionMode::Adaptive;
        inputs.domain.volumeMin = glm::vec3(-4);
        inputs.domain.volumeSize = glm::vec3(8);
        inputs.settings.levelCount = 3;
        std::string error;
        Check(inputs.geometry.opaque.Build({{{-3,0,-3},{3,0,-3},{-3,0,3},{0,1,0},0,true},
            {{3,0,-3},{3,0,3},{-3,0,3},{0,1,0},0,true}}, error), error.c_str());
        {
            auto query = inputs.geometry.opaque;
            const auto expected = query.GetTriangles();
            auto triangles = std::move(query).TakeTriangles();
            Check(triangles.size() == expected.size() && std::equal(triangles.begin(), triangles.end(), expected.begin(),
                [](const auto& a, const auto& b)
                { return a.a == b.a && a.b == b.b && a.c == b.c && a.normal == b.normal &&
                    a.owner == b.owner && a.twoSided == b.twoSided; }),
                "Consuming geometry query changed retained raw triangle values");
            VansGeometryHit hit;
            const auto measure = query.MeasureSurface(glm::vec3(-4), glm::vec3(4));
            Check(query.Empty() && !query.NearestSurface({0,1,0}, 4, hit) &&
                !query.Raycast({0,1,0}, {0,-1,0}, 4, hit) &&
                !query.IntersectsBox(glm::vec3(-4), glm::vec3(4)) && measure.area == 0.0 &&
                measure.areaNormal == glm::dvec3(0), "Consumed geometry query retained unsafe spatial query state");
            Check(query.Build(std::move(triangles), error) && query.NearestSurface({0,1,0}, 4, hit),
                "Consumed geometry query could not be rebuilt from its preserved triangle values");
        }
        inputs.geometry.staticInstanceCount = 1;
        inputs.geometry.dynamicReceivers.push_back({{-1,0,-1},{1,1,1}});
        inputs.receivers.push_back({{-1,0,-1},{1,1,1}});
        inputs.constraints.emplace();
        auto& height = inputs.constraints->height;
        height.width = height.height = 2;
        height.parameters = {8,1,0,2};
        height.heights = {0,0,0,0};
        height.ranges = {{0,0}};
        height.levels = {{0,1,1,0}};
        auto model = std::make_shared<GIWorldTemplate>();
        model->minimum = {-1,0,-1}; model->maximum = {1,1,1};
        model->cells.emplace(GIWorldCell{0,0,0,0}, GIWorldVoxel{0x10000u, 7u});
        inputs.constraints->instances.push_back(MakeGIWorldInstance(model, glm::mat4(1)));
        inputs.constraints->instances.push_back(inputs.constraints->instances.front());
        VansRenderBoundsIndex receivers;
        receivers.Build({{0u, MakeRenderBoundsFromLocalAABB(inputs.receivers.front().min,
            inputs.receivers.front().max, glm::mat4(1)), true}});
        VansGIProbeLayout built;
        Check(built.BuildFixedWorld(inputs.domain, inputs.settings, inputs.geometry, nullptr, 21, error, &receivers), error.c_str());
        VansGIFixedWorldLayoutCache cache;
        auto output = built;
        Check(!cache.TryReuse(inputs, 22, output, error) && error.empty() && output.WorldKeys() == built.WorldKeys(),
            "An empty fixed-world cache replaced the candidate output");
        auto publishedInputs = inputs;
        Check(cache.Publish(std::move(publishedInputs), built) && cache.RetainedBytes() > 0 &&
            cache.RetainedBytes() <= VansGIFixedWorldLayoutCache::MaximumRetainedBytes,
            "A complete fixed-world layout was not retained within the cache budget");
        auto equivalent = inputs;
        equivalent.constraints->instances[0].model = std::make_shared<const GIWorldTemplate>(*model);
        equivalent.constraints->instances[1].model = equivalent.constraints->instances[0].model;
        Check(cache.TryReuse(equivalent, 22, output, error) && error.empty() &&
            output.Positions().data() == built.Positions().data() && output.WorldKeys().front().sceneEpoch == 22 &&
            built.WorldKeys().front().sceneEpoch == 21,
            "Equivalent memory assets at different addresses missed the layout cache or retained the previous epoch");
        const auto retainedKeys = output.WorldKeys();
        const auto* retainedPositions = output.Positions().data();
        const auto retainedBytes = cache.RetainedBytes();
        unsigned invalidated = 0;
        const auto miss = [&](const char* label, const auto& mutate)
        {
            auto changed = inputs;
            mutate(changed);
            Check(!cache.TryReuse(changed, 23, output, error) && error.empty(), label);
            Check(output.WorldKeys() == retainedKeys && output.Positions().data() == retainedPositions &&
                cache.RetainedBytes() == retainedBytes, "A cache miss changed a published layout or cache entry");
            ++invalidated;
        };
        miss("Scene transform geometry changes reused the old layout", [&](auto& value)
        { auto triangles = value.geometry.opaque.GetTriangles(); triangles[0].a.x -= .25f;
          Check(value.geometry.opaque.Build(std::move(triangles), error), error.c_str()); });
        miss("Material sidedness changes reused the old layout", [&](auto& value)
        { auto triangles = value.geometry.opaque.GetTriangles(); triangles[0].twoSided = !triangles[0].twoSided;
          Check(value.geometry.opaque.Build(std::move(triangles), error), error.c_str()); });
        miss("Imported geometry normal changes reused the old layout", [&](auto& value)
        { auto triangles = value.geometry.opaque.GetTriangles(); triangles[0].normal = {0,-1,0};
          Check(value.geometry.opaque.Build(std::move(triangles), error), error.c_str()); });
        miss("Transmission receiver changes reused the old layout", [](auto& value)
        { value.geometry.transmissionReceivers.push_back(value.geometry.opaque.GetTriangles().front()); });
        miss("Dynamic receiver changes reused the old layout", [](auto& value)
        { value.geometry.dynamicReceivers[0].maximum.y += 1; });
        miss("Tree canopy receiver changes reused the old layout", [](auto& value) { value.receivers[0].max.y += 1; });
        miss("World region bounds changes reused the old layout", [](auto& value) { value.domain.volumeSize.x += 1; });
        miss("World-only policy changes reused the old layout", [](auto& value) { value.domain.worldOnly = true; });
        miss("Probe bias changes reused the old layout", [](auto& value) { value.domain.normalBias += .01f; });
        miss("Fixed-world hierarchy changes reused the old layout", [](auto& value) { ++value.settings.levelCount; });
        miss("Fixed-world spacing changes reused the old layout", [](auto& value) { value.settings.minProbeSpacing *= 2; });
        miss("Fixed-world trace changes reused the old layout", [](auto& value) { value.settings.trace.maxDistance += 1; });
        miss("World constraint availability changes reused the old layout", [](auto& value) { value.constraints.reset(); });
        miss("Terrain mapping changes reused the old layout", [](auto& value) { value.constraints->height.parameters.x += 1; });
        miss("Terrain pixel changes reused the old layout", [](auto& value) { value.constraints->height.heights[0] += 1; });
        miss("Terrain range changes reused the old layout", [](auto& value) { value.constraints->height.ranges[0].y += 1; });
        miss("Terrain mip addressing changes reused the old layout", [](auto& value) { ++value.constraints->height.levels[0].x; });
        miss("Voxel instance transform changes reused the old layout", [](auto& value)
        { value.constraints->instances[0].transform[3].x += 1; });
        miss("Voxel inverse transform changes reused the old layout", [](auto& value)
        { value.constraints->instances[0].inverse[3].x -= 1; });
        miss("Voxel instance bounds changes reused the old layout", [](auto& value)
        { value.constraints->instances[0].maximum.y += 1; });
        miss("Voxel template content changes reused the old layout", [](auto& value)
        { auto changedModel = std::make_shared<GIWorldTemplate>(*value.constraints->instances[1].model);
          changedModel->cells.begin()->second.optical ^= 0x10000u; value.constraints->instances[1].model = changedModel; });
        miss("Voxel template precision changes reused the old layout", [](auto& value)
        { auto changedModel = std::make_shared<GIWorldTemplate>(*value.constraints->instances[1].model);
          changedModel->voxelSize *= 2; value.constraints->instances[1].model = changedModel; });
        Check(!cache.TryReuse(inputs, 0, output, error) && !error.empty() && output.WorldKeys() == retainedKeys,
            "Invalid cache epoch replaced a live candidate");
        auto invalidInputs = inputs;
        invalidInputs.settings.levelCount = 0;
        Check(!cache.Publish(std::move(invalidInputs), built), "Invalid settings replaced the successful cached layout");
        invalidInputs = inputs;
        Check(!cache.Publish(std::move(invalidInputs), VansGIProbeLayout{}),
            "A failed or non-fixed candidate replaced the successful cached layout");
        Check(cache.TryReuse(inputs, 24, output, error) && output.WorldKeys().front().sceneEpoch == 24 &&
            output.Positions().data() == built.Positions().data(),
            "Rejected publication discarded the previous successful cache entry");
        cache.Clear();
        const auto clearedKeys = output.WorldKeys();
        Check(cache.RetainedBytes() == 0 && !cache.TryReuse(inputs, 25, output, error) && error.empty() &&
            output.WorldKeys() == clearedKeys, "Project cache clear retained an entry or changed a live layout lease");
        std::cout << "[GIProbeLayout] cache: equal-content hit, isolated epochs, invalidations=" << invalidated
            << " rejected publication preserves previous entry, clear releases cache PASS\n";
    }
    void ValidateFixedPool()
    {
        using Atlas=VansGIProbeAtlasResidency;
        constexpr uint64_t bytesPerProbe=GI_IRRADIANCE_OCTA_RES*GI_IRRADIANCE_OCTA_RES*8u+
            GI_VISIBILITY_OCTA_RES*GI_VISIBILITY_OCTA_RES*8u+GI_RADIANCE_OCTA_RES*GI_RADIANCE_OCTA_RES*8u+
            GIProbeGeometryCacheBytesPerProbe;
        std::vector<std::vector<Atlas::Source>> sources(1);
        for(uint32_t index=0;index<4096;++index)sources[0].push_back({{float(index)*2,0,0},true});
        Atlas pool;std::string error;
        Check(pool.Configure(sources,bytesPerProbe*768+500000,2048,error,true),error.c_str());
        Check(pool.Layers(0)==3 && pool.Placed(0).size()==768,"Fixed pool pinned every coarse logical position");
        const auto first=pool.GPUData();
        Check(first[0].w==0x4657534cu,"Fixed pool did not publish a per-slot directory");
        const uint32_t oldSlot=pool.Slot(0,0);
        Check(oldSlot!=Atlas::Invalid,"Initial fixed-world key is not resident");
        const uint32_t oldGeneration=first[first[1].x+oldSlot].y;
        auto changes=pool.Move({8192,0,0});
        const auto moved=pool.GPUData();
        Check(!changes.empty() && pool.Slot(0,0)==Atlas::Invalid &&
            moved[moved[1].x+oldSlot].y>oldGeneration,"Slot reuse retained the evicted key or its generation");
        std::set<uint32_t> slots;
        for(uint32_t probe:pool.Placed(0))
        {
            uint32_t slot=pool.Slot(0,probe);
            Check(slot<768 && slots.insert(slot).second && moved[moved[1].x+slot].x==probe,
                "Fixed pool aliases live keys across physical slots");
        }
    }
    void ValidateStrictFrustum()
    {
        // 恒等 Vulkan 视锥：x/y 在 [-1,1]，z 在 [0,1]；逐面测试包括 near/far。
        const glm::mat4 projection(1.0f);
        Check(GI_ProbeCenterInView(projection,{0,0,.5f}),"Strict frustum rejected an interior center");
        for (glm::vec3 outside : {glm::vec3(-1.001f,0,.5f),glm::vec3(1.001f,0,.5f),
            glm::vec3(0,-1.001f,.5f),glm::vec3(0,1.001f,.5f),
            glm::vec3(0,0,-.001f),glm::vec3(0,0,1.001f)})
            Check(!GI_ProbeCenterInView(projection,outside),"Strict frustum expanded a plane by probe support");
        Check(GI_ProbeCenterInView(projection,{1,0,.5f}) &&
            !GI_ProbeCenterInView(projection,{1.001f,0,.5f}),"Relocation may cross the strict frustum");
        Check(!GI_ProbeCenterInView(projection,{std::numeric_limits<float>::quiet_NaN(),0,0}),
            "Strict frustum accepted an invalid center");
    }
    void ValidateSupportFrustum()
    {
        const glm::mat4 projection(1.0f);
        for(float spacing:{.5f,1.f,2.f,4.f,8.f,16.f,32.f})
        {
            // 最终 stencil reach 已含0.45*spacing；此处只再加入 receiver bias。
            const float reach=glm::length(glm::vec3(spacing))+spacing*.45f,bias=.2f,radius=reach+bias;
            for(glm::vec3 boundary:{glm::vec3(-1-radius,0,.5f),glm::vec3(1+radius,0,.5f),
                glm::vec3(0,-1-radius,.5f),glm::vec3(0,1+radius,.5f),
                glm::vec3(0,0,-radius),glm::vec3(0,0,1+radius)})
            {
                Check(GI_ProbeCenterInSupportView(projection,boundary,radius,{0,0}),
                    "World support radius rejected a six-plane boundary");
                const auto direction=glm::normalize(boundary-glm::vec3(0,0,.5f));
                Check(!GI_ProbeCenterInSupportView(projection,boundary+direction*.01f,radius,{0,0}),
                    "World support radius admitted a point beyond its declared reach");
            }
        }
        Check(!GI_ProbeCenterInView(projection,{1.01f,0,.5f}) &&
            GI_ProbeCenterInSupportView(projection,{1.01f,0,.5f},0,{.02f,.01f}),
            "Current NDC jitter did not preserve an actual edge receiver");
        Check(!GI_ProbeCenterInSupportView(projection,{1.021f,0,.5f},0,{.02f,.01f}) &&
            !GI_ProbeCenterInSupportView(projection,{0,1.011f,.5f},0,{.02f,.01f}),
            "Jitter expanded an unrelated axis or exceeded its NDC guard");
        Check(!GI_ProbeCenterInSupportView(projection,{0,0,-.001f},0,{.5f,.5f}) &&
            !GI_ProbeCenterInSupportView(projection,{0,0,1.001f},0,{.5f,.5f}),
            "NDC jitter expanded near or far planes");
        // 真实透视平面未归一化，世界半径必须乘平面法向长度。
        glm::mat4 perspective(0.f);perspective[0][0]=2;perspective[1][1]=3;
        perspective[2][2]=-10.f/9.f;perspective[2][3]=-1;perspective[3][2]=-10.f/9.f;
        const float edge=2.5f+.2f*std::sqrt(5.f)*.5f;
        Check(GI_ProbeCenterInSupportView(perspective,{edge,0,-5},.2f,{0,0}) &&
            !GI_ProbeCenterInSupportView(perspective,{edge+.001f,0,-5},.2f,{0,0}) &&
            GI_ProbeCenterInSupportView(perspective*7.f,{edge,0,-5},.2f,{0,0}),
            "Support radius changed under perspective plane scaling");
        const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
        Check(!GI_ProbeCenterInSupportView(projection,{nan,0,0},1,{0,0}) &&
            !GI_ProbeCenterInSupportView(projection,{0,0,.5f},nan,{0,0}) &&
            !GI_ProbeCenterInSupportView(projection,{0,0,.5f},1,{inf,0}) &&
            !GI_ProbeCenterInSupportView(projection,{0,0,.5f},-1,{0,0}) &&
            !GI_ProbeCenterInSupportView(projection,{0,0,.5f},1,{-.01f,0}) &&
            !GI_ProbeCenterInSupportView(glm::mat4(0),{0,0,.5f},1,{0,0}),
            "Support envelope accepted invalid geometry, radius, guard or plane");
    }
    void ValidateClipmap()
    {
        GIProbeRegionDesc hardwareRegion;
        hardwareRegion.followView = true;
        hardwareRegion.worldOnly = false;
        hardwareRegion.overrideGridDimensions = true;
        hardwareRegion.gridDimensions = {24,16,24};
        VansGISettings hardwareSettings;
        hardwareSettings.world.enabled = false;
        hardwareSettings.regions = {hardwareRegion};
        Check(ResolveGIRegion(hardwareRegion).scrolling && BuildActiveGIRegionOrder(hardwareSettings).size() == 1,
            "Hardware geometry clipmap incorrectly depends on the terrain/vegetation field");
        std::vector<VansGIProbeClipmapLevel> levels;
        for (uint32_t level = 0; level < 7; ++level)
            levels.push_back({level == 0 ? glm::uvec3(24,16,24) :
                (level == 1 ? glm::uvec3(16,12,16) : glm::uvec3(16,8,16)),
                std::ldexp(.5f, static_cast<int>(level)), glm::vec3(0)});
        VansGIProbeClipmap clipmap;
        std::string error;
        Check(clipmap.Initialize(levels,error),error.c_str());
        Check(clipmap.LevelCount()==7 && clipmap.ProbeCount()==22528 && clipmap.ArrayLayerCount()==88,
            "Clipmap storage depends on world extent or lost the planned near-field density");
        // 最细一格内往返移动时，相机包络可连续变化，probe 基准位置与物理身份必须逐位不变。
        const auto anchored=clipmap;
        for(glm::vec3 view:{glm::vec3(.01f,.02f,.03f),glm::vec3(.499f,.498f,.497f),glm::vec3(0)})
        {
            std::vector<VansGIProbeClipmapScroll> changes;
            Check(clipmap.Move(view,changes,error)&&changes.empty(),"Sub-cell camera motion recycled snapped probes");
            for(uint32_t level=0;level<clipmap.LevelCount();++level)
                for(uint32_t id=0;id<clipmap.Grid(level).ProbeCount();++id)
                    Check(clipmap.Grid(level).Position(id)==anchored.Grid(level).Position(id)&&
                        clipmap.ArrayLayer(level,id)==anchored.ArrayLayer(level,id)&&clipmap.ArrayTile(level,id)==anchored.ArrayTile(level,id),
                        "Sub-cell camera motion moved a world-space probe or changed its array identity");
        }
        std::vector<uint8_t> occupied(clipmap.ArrayLayerCount()*256u,0);
        for(uint32_t level=0;level<clipmap.LevelCount();++level)
            for(uint32_t id=0;id<clipmap.Grid(level).ProbeCount();++id)
            {
                const auto address=clipmap.ArrayLayer(level,id)*256u+clipmap.ArrayTile(level,id);
                Check(address<occupied.size() && occupied[address]++==0,"Clipmap array tiles alias across levels");
            }
        std::mt19937 random(59031);
        std::uniform_real_distribution<float> step(-.7f,.7f);
        glm::vec3 center(0);
        uint64_t checked=0;
        for(uint32_t frame=0;frame<80;++frame)
        {
            auto previous=clipmap;
            center += frame%19u==0 ? glm::vec3(-123.f,47.f,91.f) : glm::vec3(step(random),step(random),step(random));
            std::vector<VansGIProbeClipmapScroll> changes;
            Check(clipmap.Move(center,changes,error),error.c_str());
            Check(clipmap.ProbeCount()==22528 && clipmap.ArrayLayerCount()==88,"Moving clipmap resized storage");
            std::vector<std::set<uint32_t>> entering(clipmap.LevelCount());
            for(const auto& change:changes)
            {
                Check(change.level<clipmap.LevelCount() && !change.entering.empty(),"Invalid entering-plane record");
                entering[change.level].insert(change.entering.begin(),change.entering.end());
                Check(entering[change.level].size()==change.entering.size(),"Entering slabs overlap");
            }
            for(uint32_t level=0;level<clipmap.LevelCount();++level)
            {
                const auto& grid=clipmap.Grid(level);
                // 独立从相机与层尺寸推导世界格范围，不复用 Move 的 slab 划分。
                const auto dimensions=levels[level].dimensions;
                // 本工作树 GLM 的 vector/scalar 除法先计算整数倒数；参考格范围逐轴用标量整数除法。
                const glm::ivec3 halfDimensions(dimensions.x/2u,dimensions.y/2u,dimensions.z/2u);
                const auto expected=glm::ivec3(glm::floor(center/levels[level].spacing))-halfDimensions;
                if(grid.Origin()!=expected || grid.Center()!=center)
                    std::cerr<<"[GIProbeClipmap] frame="<<frame<<" level="<<level<<" spacing="<<levels[level].spacing
                        <<" center="<<center.x<<","<<center.y<<","<<center.z
                        <<" expected="<<expected.x<<","<<expected.y<<","<<expected.z
                        <<" actual="<<grid.Origin().x<<","<<grid.Origin().y<<","<<grid.Origin().z
                        <<" storedCenter="<<grid.Center().x<<","<<grid.Center().y<<","<<grid.Center().z<<'\n';
                Check(grid.Origin()==expected && grid.Center()==center,"Clipmap origin is not snapped to the level lattice");
                for(uint32_t id=0;id<grid.ProbeCount();++id)
                {
                    const auto world=grid.WorldCell(id);
                    const bool retained=glm::all(glm::greaterThanEqual(world,previous.Grid(level).Origin())) &&
                        glm::all(glm::lessThan(world,previous.Grid(level).Origin()+glm::ivec3(levels[level].dimensions)));
                    Check((entering[level].count(id)==0)==retained,"Clipmap recycled an overlapping world cell or retained an old place");
                    if(retained)Check(previous.Grid(level).WorldCell(id)==world && previous.Grid(level).Position(id)==grid.Position(id),
                        "Overlapping probes moved with the camera");
                    ++checked;
                }
            }
        }
        std::vector<VansGIProbeClipmapScroll> changes{{99u,{7u}}};
        const auto previous=clipmap;
        Check(!clipmap.Move({NAN,0,0},changes,error) && changes.size()==1 && changes[0].level==99u,
            "Rejected camera destroyed unconsumed scroll work");
        for(uint32_t level=0;level<clipmap.LevelCount();++level)
            Check(clipmap.Grid(level).Origin()==previous.Grid(level).Origin(),"Rejected camera partially moved levels");
        auto invalid=levels;invalid[3].spacing=NAN;
        Check(!clipmap.Initialize(invalid,error) && clipmap.ProbeCount()==22528,"Failed clipmap replacement discarded active storage");
        Check(clipmap.Move(center,changes,error) && changes.empty(),"Stationary clipmap scheduled new geometry");
        Check(clipmap.Initialize({{{9,10,11},1.f,{}},{{8,8,8},2.f,{}}},error),error.c_str());
        Check(clipmap.ProbeCount()==1502 && clipmap.ArrayLayerCount()==6 && clipmap.FirstProbe(1)==990 &&
            clipmap.FirstArrayLayer(1)==4 && clipmap.ArrayLayer(1,0)==4,
            "Non-aligned level shared the preceding level's padded array layer");
        bool rejected=false;
        try{(void)clipmap.ArrayTile(0,990);}catch(const std::out_of_range&){rejected=true;}
        Check(rejected,"Out-of-range probe aliased another tile");
        Check(clipmap.Initialize({{{8,8,8},2.f,{}},{{8,8,8},.125f,{}}},error),error.c_str());
        changes={{99u,{7u}}};
        Check(!clipmap.Move({200000.f,0,0},changes,error) && clipmap.Grid(0).Center()==glm::vec3(0) &&
            clipmap.Grid(1).Center()==glm::vec3(0) && changes[0].level==99u,
            "A later precision failure partially published earlier clipmap levels");
        Check(clipmap.Initialize({},error) && clipmap.ProbeCount()==0 && clipmap.ArrayLayerCount()==0,
            "Disabled clipmap retained storage");
        std::cout<<"[GIProbeClipmap] checked="<<checked<<" fixed slots, array ranges, snapped levels, retained world identity and atomic rejection PASS\n";
    }
    void BuildQuery(VansTriangleGeometryQuery& query, std::vector<VansGeometryTriangle> triangles)
    {
        std::string error;
        Check(query.Build(std::move(triangles), error), error.c_str());
    }
    void ValidateScrollingGrid()
    {
        VansGIScrollingGrid grid;
        std::string error;
        Check(grid.Initialize({9,10,11}, 0.75f, {-0.01f,-10.0f,9.0f}, error), error.c_str());
        std::mt19937 random(7319);
        std::uniform_real_distribution<float> step(-2.0f,2.0f);
        uint64_t checked = 0;
        for (uint32_t iteration = 0; iteration < 150; ++iteration)
        {
            std::vector<glm::ivec3> previous(grid.ProbeCount());
            for (uint32_t id = 0; id < previous.size(); ++id) previous[id] = grid.WorldCell(id);
            const auto oldOrigin = grid.Origin();
            const auto next = iteration % 19u == 0u ? grid.Center() + glm::vec3(100,-80,90) :
                grid.Center() + glm::vec3(step(random), step(random), step(random));
            std::vector<uint32_t> entering;
            Check(grid.Move(next, entering, error), error.c_str());
            const std::set<uint32_t> changed(entering.begin(), entering.end());
            Check(changed.size() == entering.size() && std::is_sorted(entering.begin(), entering.end()), "scroll entering planes overlap");
            std::set<uint32_t> addresses;
            const auto dimensions = glm::ivec3(grid.Dimensions());
            for (int z = 0; z < dimensions.z; ++z) for (int y = 0; y < dimensions.y; ++y) for (int x = 0; x < dimensions.x; ++x)
            {
                const auto world = grid.Origin() + glm::ivec3(x,y,z);
                const uint32_t id = grid.PhysicalIndex(world);
                Check(id < grid.ProbeCount() && addresses.insert(id).second && grid.WorldCell(id) == world,
                    "scrolling world/physical mapping is not bijective");
                const bool reused = glm::all(glm::greaterThanEqual(world, oldOrigin)) && glm::all(glm::lessThan(world, oldOrigin + dimensions));
                Check((changed.count(id) == 0) == reused && (!reused || previous[id] == world),
                    "scroll reused stale history or cleared an overlapping world position");
                ++checked;
            }
            Check(glm::all(glm::greaterThanEqual(grid.BlendMinimum(), grid.Minimum() + 0.5f * grid.Spacing())) &&
                glm::all(glm::lessThanEqual(grid.BlendMinimum() + grid.BlendSize(), grid.Minimum() + (glm::vec3(grid.Dimensions()) - 0.5f) * grid.Spacing())),
                "continuous blend envelope escapes actual probe support");
        }
        std::vector<uint32_t> entering;
        Check(grid.Move({0.7499f,0,0}, entering, error), error.c_str());
        const auto before = grid.BlendMinimum();
        Check(grid.Move({0.7501f,0,0}, entering, error), error.c_str());
        Check(entering.size() == 110 && std::abs((grid.BlendMinimum().x-before.x)-0.0002f) < 1e-6f,
            "single-plane scroll snapped the blend envelope or reset full volume");
        const auto savedOrigin = grid.Origin(); const auto savedCenter = grid.Center(); const auto savedEntering = entering;
        Check(!grid.Move({NAN,0,0}, entering, error) && grid.Origin() == savedOrigin && grid.Center() == savedCenter && entering == savedEntering,
            "invalid scrolling input partially mutated state");
        Check(!grid.Move({100000000.0f,0,0}, entering, error), "scrolling accepted imprecise world coordinates");
        Check(!grid.Initialize({0,8,8}, 1, {}, error) && grid.Origin() == savedOrigin, "invalid scrolling dimensions replaced valid grid");
        Check(grid.Move(savedCenter, entering, error) && entering.empty(), "stationary grid clears history");
        GIResolvedRegion region; region.scrolling = true; region.scrollOffset = grid.RingOffset(); region.blendCenter = grid.Center();
        region.volumeMin = grid.Minimum(); region.volumeSize = glm::vec3(grid.Dimensions())*grid.Spacing();
        region.gridDimensions = grid.Dimensions(); region.probeSpacing = grid.Spacing(); region.probeCount = grid.ProbeCount();
        const auto packet = BuildGIProbeLayoutGPUData({region}, nullptr);
        Check(packet.state.size() == 12 && packet.state[3].w == 10 && packet.state[10] == glm::uvec4(grid.RingOffset(),1u) &&
            glm::uintBitsToFloat(packet.state[11]) == glm::vec4(grid.Center(),0), "GPU scrolling metadata lost ring identity or continuous center");
        std::cout << "[GIProbeLayout] scrolling: checked=" << checked << " negative coordinates, non-power dimensions, history overlap, teleport, continuous fade, atomic rejection PASS\n";
    }
    void ValidateAtlasResidency()
    {
        using Atlas=VansGIProbeAtlasResidency;
        std::vector<std::vector<Atlas::Source>> sources(1);
        for(uint32_t id=0;id<6*Atlas::ProbesPerPage;++id)
            sources[0].push_back({glm::vec3(float(id/Atlas::ProbesPerPage)*32.f,0,0),id<Atlas::ProbesPerPage});
        constexpr uint64_t pageBytes=uint64_t(Atlas::ProbesPerPage)*(8*(GI_IRRADIANCE_OCTA_RES*GI_IRRADIANCE_OCTA_RES+GI_RADIANCE_OCTA_RES*GI_RADIANCE_OCTA_RES+GI_VISIBILITY_OCTA_RES*GI_VISIBILITY_OCTA_RES)+GIProbeGeometryCacheBytesPerProbe);
        Atlas atlas;std::string error;
        Check(atlas.Configure(sources,pageBytes*3,2048,error),error.c_str());
        Check(atlas.Layers(0)==3 && atlas.Placed(0).size()==768,"Atlas cache did not honor byte capacity");
        auto initial=atlas.GPUData();
        const auto layer=[](const auto& data,uint32_t page){return data[data[0].x+page/4][page%4];};
        Check(layer(initial,0)!=Atlas::Invalid && layer(initial,5)==Atlas::Invalid,"Initial coarse/fine residency incorrect");
        Check(!atlas.NeedsMove({1,0,0}) && atlas.Move({1,0,0}).empty(),"Same camera cell churned pages");
        auto changes=atlas.Move({160,0,0});auto moved=atlas.GPUData();
        Check(changes.size()==1 && changes[0].placed.size()==768 && changes[0].cleared.size()==1024,
            "Teleport did not invalidate both evicted and incoming logical IDs");
        Check(layer(moved,0)==layer(initial,0) && layer(moved,5)!=Atlas::Invalid && layer(moved,1)==Atlas::Invalid,
            "Teleport lost coarse coverage or retained stale near-view pages");
        std::set<uint32_t> unique;
        for(uint32_t p=0;p<6;++p)if(layer(moved,p)!=Atlas::Invalid)
            Check(unique.insert(layer(moved,p)).second && layer(moved,p)<3,"Logical pages alias a resident layer");
        Check(!atlas.Configure(sources,pageBytes,2048,error) && atlas.GPUData()==moved,
            "Unrepresentable coarse cache partially replaced resident state");
        const auto again=atlas.Move({0,0,0});
        Check(!again.empty() && layer(atlas.GPUData(),1)!=Atlas::Invalid,"Returning view failed to repopulate pages");
        std::cout<<"[GIAtlasResidency] byte capacity, stable coarse coverage, teleport, return, layer reuse and atomic failure PASS\n";
    }
    void Report(const char* label, const VansGIProbeLayout& layout)
    {
        const auto& stats = layout.Stats();
        for (const auto& leaf : layout.Leaves())
            for (uint32_t probe : leaf.probes)
            {
                if (probe == GIInvalidAddress) continue;
                const auto& p = layout.Positions()[probe];
                const float range = glm::uintBitsToFloat(p.metadata.y);
                Check(std::isfinite(range) && range > 0.0f, "invalid local visibility range");
                // 独立枚举每个叶角点，以及对该角点最远的允许位移。
                for (uint32_t corner = 0; corner < 8; ++corner)
                {
                    glm::vec3 delta;
                    for (uint32_t axis = 0; axis < 3; ++axis)
                        delta[axis] = leaf.minimumAndSpacing[axis] + ((corner >> axis) & 1u) * leaf.minimumAndSpacing.w - p.positionAndSpacing[axis];
                    Check(range + .0001f >= glm::length(delta) + .45f * p.positionAndSpacing.w,
                        "local distance clamp clips a receiver in a coarse/fine stencil");
                }
            }
        size_t maximumSources = 0, overEight = 0;
        for (const auto& leaf : layout.Leaves())
        {
            std::set<uint32_t> used;
            for (uint32_t probe : leaf.probes)
                if (probe != GIInvalidAddress) used.insert(probe);
            maximumSources = (std::max)(maximumSources, used.size()); overEight += used.size() > 8;
        }
        std::cout << "[GIProbeLayout] " << label << " probes=" << layout.Positions().size() << " leaves=" << layout.Leaves().size()
            << " spacing=" << stats.finestSpacing << ".." << stats.coarsestSpacing << " transitions=" << stats.transitionFaces
            << " constraints=" << stats.constrainedPositions
            << " physicalSources=" << maximumSources << " overEight=" << overEight << " stencils=" << layout.Stencils().size() << '\n';
    }
    glm::vec3 Corner(uint32_t i) { return {float(i & 1u), float((i >> 1u) & 1u), float((i >> 2u) & 1u)}; }
    std::map<uint32_t, double> Weights(const VansGIProbeLayout& layout, uint32_t index, glm::dvec3 point)
    {
        const auto& leaf = layout.Leaves()[index];
        const auto fraction = glm::clamp((point - glm::dvec3(leaf.minimumAndSpacing)) / double(leaf.minimumAndSpacing.w), glm::dvec3(0), glm::dvec3(1));
        std::map<uint32_t, double> result;
        for (uint32_t corner = 0; corner < 8; ++corner)
        {
            const auto blend = glm::mix(1.0 - fraction, fraction, glm::dvec3(Corner(corner)));
            const double weight = blend.x * blend.y * blend.z;
            for (uint32_t slot = 0; slot < 8; ++slot)
            {
                if (leaf.probes[slot] == GIInvalidAddress) continue;
                const double coefficient = leaf.metadata.w == GIInvalidAddress ? double(slot == corner) :
                    layout.Stencils()[leaf.metadata.w].weights[slot * 8u + corner];
                if (coefficient * weight > 0) result[leaf.probes[slot]] += coefficient * weight;
            }
        }
        return result;
    }
    void CheckContinuity(const VansGIProbeLayout& layout, uint32_t a, uint32_t b, glm::dvec3 point)
    {
        const auto first = Weights(layout, a, point); auto difference = first;
        for (const auto& [probe, weight] : Weights(layout, b, point)) difference[probe] -= weight;
        for (const auto& [probe, weight] : difference)
            if (std::abs(weight) > 0.00003)
            {
                std::cerr << "[GIProbeLayout] discontinuous leaves=" << a << ',' << b << " source=" << probe
                    << " difference=" << weight << " point=" << point.x << ',' << point.y << ',' << point.z << '\n';
                throw std::runtime_error("adjacent leaves disagree on physical probe contributions");
            }
    }
    void ValidatePackedLayout(const VansGIProbeLayout& layout, const std::vector<GIResolvedRegion>& regions)
    {
        const auto packed = BuildGIProbeLayoutGPUData(regions, &layout);
        const auto& data=packed.state;
        const auto& topology=packed.topology;
        Check(data[0].x == (1u << regions.size()) - 1u && data[0].y == regions.size() && data[0].z == 5, "GPU layout header differs from current protocol");
        const uint32_t roots = data[0].w, nodes = data[1].x, leaves = data[1].y;
        const uint32_t positions = data[1].z, stencils = data[1].w;
        Check(data.size()==5u+regions.size()*5u && roots == 1u && nodes >= roots && leaves >= nodes && positions >= leaves &&
            stencils >= positions && data[3].y == stencils + layout.Stencils().size() * 16u &&
            data[3].z == layout.ParentCells().size() && topology.size() == data[3].y + layout.ParentCells().size() * 4u,
            "GPU section offsets overlap or exceed allocation");
        uint32_t accumulated = 0;
        for (uint32_t region = 0; region < regions.size(); ++region)
        {
            const auto metadata = data[5u + region * 5u + 3u];
            Check(metadata.z == accumulated, "region physical ranges are not contiguous");
            accumulated += metadata.w;
            Check(accumulated <= layout.Positions().size(), "region range escapes physical position buffer");
            for (uint32_t local = 0; local < metadata.w; ++local)
            {
                glm::vec4 position;
                std::memcpy(&position, &topology[positions + 2u * (metadata.z + local)], sizeof(position));
                Check(position == layout.Positions()[metadata.z + local].positionAndSpacing &&
                    layout.Positions()[metadata.z + local].metadata.x == region, "GPU local physical index maps to another region");
            }
        }
        Check(accumulated == layout.Positions().size(), "GPU layout omitted physical probes");
        for (uint32_t leaf = 0; leaf < layout.Leaves().size(); ++leaf)
        {
            const auto& source = layout.Leaves()[leaf];
            const auto range = data[5u + source.metadata.x * 5u + 3u];
            for (uint32_t corner = 0; corner < 8; ++corner)
            {
                const uint32_t global = topology[leaves + leaf * 4u + 1u + corner / 4u][corner % 4u];
                Check(global == source.probes[corner], "GPU corner address changed during packing");
                if (global == GIInvalidAddress) continue;
                Check(global >= range.z && global - range.z < range.w, "GPU leaf addresses another region atlas");
            }
        }
        auto changed = regions;
        if (!changed.empty()) { changed[0].normalBias = 0.137f; changed[0].volumeFadeDistance = 2.375f; changed[0].priority = 4.5f; }
        const auto regularPacket = BuildGIProbeLayoutGPUData(changed, nullptr);
        const auto& regular=regularPacket.state;
        Check(regularPacket.topology.size()==1u,"Regular grid allocated sparse topology");
        Check(regular[0].x == 0 && regular.size() == 5u + regions.size() * 5u, "regular layout allocated sparse position data");
        if (!changed.empty())
        {
            glm::vec4 bias, trace;
            std::memcpy(&bias, &regular[6], sizeof(bias)); std::memcpy(&trace, &regular[9], sizeof(trace));
            Check(bias.w == changed[0].normalBias && trace.y == changed[0].volumeFadeDistance && trace.z == changed[0].priority,
                "runtime query parameters missing from GPU region records");
        }
    }

    void ValidateResourceInvalidation()
    {
        VansGISettings baseline; NormalizeGISettings(baseline);
        auto changed = baseline; changed.regions[0].raysPerProbe = 100u;
        Check(!GISettingsResourceLayoutEquals(baseline, changed), "ray count change reused incompatible hit capacity");
        changed = baseline; changed.placement.maxRaysPerFrame += 1u;
        Check(!GISettingsResourceLayoutEquals(baseline, changed), "regular layout ignored frame budget change");
        baseline.regions.push_back(baseline.regions[0]); baseline.regions.back().stableId = 92;
        changed = baseline; changed.selectedRegionIndex = 1;
        Check(GISettingsResourceLayoutEquals(baseline, changed), "Diagnostic selection invalidated the rendering layout");
        const auto baselineOrder = BuildActiveGIRegionOrder(baseline);
        const auto selectedOrder = BuildActiveGIRegionOrder(changed);
        Check(baselineOrder.size() == selectedOrder.size() && selectedOrder[0]->stableId == baselineOrder[0]->stableId &&
            selectedOrder[1]->stableId == baselineOrder[1]->stableId, "Diagnostic selection reordered physical regions");
        changed.regions[1].enabled = false;
        const auto disabledOrder = BuildActiveGIRegionOrder(changed);
        Check(disabledOrder.size() == 1 && disabledOrder[0]->stableId == baseline.regions[0].stableId,
            "Selecting a disabled region hid an active region");
        baseline.regions[0].mode = GIProbeRegionMode::Adaptive;
        changed = baseline; changed.regions[0].normalBias += 0.125f;
        Check(!GISettingsResourceLayoutEquals(baseline, changed), "geometry demand bias did not rebuild automatic layout");
        changed = baseline; changed.placement.parentProbeMaxSize = 2.5f;
        Check(!GISettingsResourceLayoutEquals(baseline, changed), "parent size did not invalidate physical layout");
        auto normalized = baseline.placement; normalized.parentProbeMaxSize = NAN;
        NormalizeGIProbePlacementSettings(normalized);
        Check(normalized.parentProbeMaxSize == 5.0f, "invalid parent size did not use its configuration default");
        changed = baseline; changed.regions[0].priority += 1.0f;
        Check(!GISettingsResourceLayoutEquals(baseline, changed), "refinement priority did not rebuild automatic layout");
        changed = baseline; changed.regions[0].volumeFadeDistance += 0.25f;
        Check(GISettingsResourceLayoutEquals(baseline, changed), "query fade unnecessarily rebuilt geometry layout");
        baseline.world.enabled = true; baseline.regions[1].worldOnly = true; baseline.regions[1].followView = true;
        changed = baseline; changed.regions[1].normalBias += 0.125f; changed.regions[1].priority += 1.0f;
        Check(GISettingsResourceLayoutEquals(baseline, changed), "rolling regular query parameters unnecessarily rebuilt fixed adaptive regions");
        changed = baseline; changed.regions[1].followView = false;
        Check(!GISettingsResourceLayoutEquals(baseline, changed), "scrolling mode switch reused incompatible layout metadata");
    }
    std::vector<VansGeometryTriangle> Floor()
    {
        return {{{-32,-9.25f,-32}, {-32,-9.25f,32}, {32,-9.25f,32}},
                {{-32,-9.25f,-32}, {32,-9.25f,32}, {32,-9.25f,-32}}};
    }
    GIResolvedRegion Region()
    {
        GIProbeRegionDesc region; region.mode = GIProbeRegionMode::Adaptive; region.center = {0,-8,0}; region.probeSpacing = 4;
        region.gridDimensions = {4,2,4}; region.overrideGridDimensions = true;
        return ResolveGIRegion(region);
    }
    void AddWall(std::vector<VansGeometryTriangle>& triangles)
    {
        triangles.push_back({{0.75f,-15,-32},{0.75f,4,32},{0.75f,-15,32},{1,0,0}});
        triangles.push_back({{0.75f,-15,-32},{0.75f,4,-32},{0.75f,4,32},{1,0,0}});
    }
    void AddBox(std::vector<VansGeometryTriangle>& triangles, glm::vec3 minimum, glm::vec3 maximum)
    {
        for (int axis = 0; axis < 3; ++axis) for (int side = 0; side < 2; ++side)
        {
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            glm::vec3 a = minimum, b, c, d, n(0);
            a[axis] = side ? maximum[axis] : minimum[axis]; n[axis] = side ? 1.0f : -1.0f;
            b = c = d = a; b[u] = c[u] = maximum[u]; c[v] = d[v] = maximum[v];
            triangles.push_back({a,b,c,n}); triangles.push_back({a,c,d,n});
        }
    }
    uint32_t Oracle(const VansGIProbeLayout& layout, uint32_t region, glm::vec3 point)
    {
        const auto& volume = layout.Regions()[region]; const glm::vec3 minimum(volume.volumeMinAndRootSpacing);
        const glm::vec3 maximum = minimum + glm::vec3(volume.volumeSizeAndBias);
        if (glm::any(glm::lessThan(point, minimum)) || glm::any(glm::greaterThan(point, maximum)))
            return GIInvalidAddress;
        for (uint32_t i = 0; i < layout.Leaves().size(); ++i)
        {
            const auto& leaf = layout.Leaves()[i]; const glm::vec3 lo(leaf.minimumAndSpacing);
            bool contains = leaf.metadata.x == region;
            for (int axis = 0; axis < 3; ++axis)
                contains &= point[axis] >= lo[axis] && (point[axis] < lo[axis] + leaf.minimumAndSpacing.w ||
                    (point[axis] == maximum[axis] && point[axis] <= lo[axis] + leaf.minimumAndSpacing.w));
            if (contains) return i;
        }
        return GIInvalidAddress;
    }
    void ValidateTopology(const VansGIProbeLayout& layout, float minimumSpacing)
    {
        std::vector<uint32_t> references(layout.Positions().size(), 0);
        for (uint32_t index = 0; index < layout.Leaves().size(); ++index)
        {
            const auto& leaf = layout.Leaves()[index]; const glm::vec3 minimum(leaf.minimumAndSpacing);
            const float spacing = leaf.minimumAndSpacing.w;
            Check(spacing + 1e-6f >= minimumSpacing, "leaf subdivided below configured minimum");
            Check(leaf.metadata.w == GIInvalidAddress || leaf.metadata.w < layout.Stencils().size(), "invalid interpolation stencil address");
            for (uint32_t corner = 0; corner < 8; ++corner)
            {
                const uint32_t address = leaf.probes[corner];
                if (address == GIInvalidAddress) continue;
                Check(address < layout.Positions().size(), "leaf has out-of-range physical address");
                ++references[address];
                const auto& probe = layout.Positions()[address];
                Check(probe.metadata.x == leaf.metadata.x, "interpolation source crosses region atlas");
                if (leaf.metadata.w == GIInvalidAddress)
                    Check(glm::length(glm::vec3(probe.positionAndSpacing) - minimum - Corner(corner) * spacing) < 0.0001f,
                        "unconstrained corner does not match its interpolation slot");
            }
            // 每个面的九点独立验证平衡，避免只检查求解器自己的面中心邻居表。
            for (uint32_t face = 0; face < 6; ++face)
            for (float u : {0.13f,0.5f,0.87f}) for (float v : {0.13f,0.5f,0.87f})
            {
                const int axis = int(face / 2u);
                glm::vec3 position = minimum;
                position[axis] += face & 1u ? spacing + minimumSpacing * 0.01f : -minimumSpacing * 0.01f;
                position[(axis+1)%3] += spacing * u; position[(axis+2)%3] += spacing * v;
                const uint32_t neighbor = layout.LocateLeaf(leaf.metadata.x, position);
                if (neighbor != GIInvalidAddress)
                {
                    Check(std::abs(int(layout.Leaves()[neighbor].metadata.y) - int(leaf.metadata.y)) <= 1,
                        "adjacent demanded leaves differ by more than one level");
                    position[axis] = minimum[axis] + ((face & 1u) ? spacing : 0.0f);
                    CheckContinuity(layout, index, neighbor, glm::dvec3(position));
                }
            }
            for (uint32_t face = 0; face < 6; ++face)
            {
                const uint32_t neighbor = layout.CoarseNeighbors()[index][face];
                Check(bool(leaf.metadata.z & (1u << face)) == (neighbor != GIInvalidAddress), "transition face mask lost neighbor");
                if (neighbor != GIInvalidAddress)
                    Check(layout.Leaves()[neighbor].metadata.y + 1 == leaf.metadata.y, "coarse boundary metadata is not balanced");
            }
            for (int z = -1; z <= 1; ++z) for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x)
            {
                if (std::abs(x) + std::abs(y) + std::abs(z) < 2) continue;
                const glm::ivec3 direction(x,y,z);
                for (float fraction : {0.13f,0.5f,0.87f})
                {
                    glm::vec3 point = minimum + spacing * fraction, outside = point;
                    for (int axis = 0; axis < 3; ++axis) if (direction[axis])
                    {
                        point[axis] = minimum[axis] + (direction[axis] > 0 ? spacing : 0.0f);
                        outside[axis] = point[axis] + direction[axis] * minimumSpacing * 0.01f;
                    }
                    const uint32_t neighbor = layout.LocateLeaf(leaf.metadata.x, outside);
                    if (neighbor == GIInvalidAddress) continue;
                    Check(std::abs(int(layout.Leaves()[neighbor].metadata.y) - int(leaf.metadata.y)) <= 1,
                        "edge or corner neighbor differs by more than one level");
                    CheckContinuity(layout, index, neighbor, glm::dvec3(point));
                }
            }
        }
        for (const auto& cell : layout.ParentCells())
        {
            Check(cell.metadata.w == GIInvalidAddress, "parent GI used a virtual corner stencil");
            for (uint32_t corner = 0; corner < 8; ++corner)
            {
                const auto address = cell.probes[corner];
                if (address == GIInvalidAddress) continue;
                Check(address < references.size(), "parent physical address outside atlas");
                ++references[address];
                const auto& probe = layout.Positions()[address];
                Check(probe.metadata.x == cell.metadata.x && probe.metadata.z == 1u && probe.metadata.w == cell.metadata.y,
                    "parent source did not retain independent region and level ownership");
                Check(glm::length(glm::vec3(probe.positionAndSpacing) - glm::vec3(cell.minimumAndSpacing) - Corner(corner) * cell.minimumAndSpacing.w) < .0001f,
                    "parent corner is derived from a different physical origin");
                Check(probe.positionAndSpacing.w == cell.minimumAndSpacing.w, "parent relocation uses child spacing");
                Check(glm::uintBitsToFloat(probe.metadata.y) + .0001f >= cell.minimumAndSpacing.w * (std::sqrt(3.0f) + .45f),
                    "parent visibility range clips the coarse cell");
            }
        }
        for (uint32_t node = 0; node < layout.Nodes().size(); ++node)
        {
            const auto& entry = layout.Nodes()[node];
            Check(entry.lighting.x == GIInvalidAddress || entry.lighting.x < layout.ParentCells().size(), "parent cell index out of range");
            Check(entry.lighting.y == GIInvalidAddress || entry.lighting.y < node, "parent traversal is cyclic or forward-linked");
        }
        for (uint32_t count : references) Check(count > 0, "unreferenced physical probe allocated");
        for (uint32_t index = 0; index < layout.Leaves().size(); ++index)
        for (uint32_t corner = 0; corner < 8; ++corner)
        {
            const auto& leaf = layout.Leaves()[index];
            const auto point = glm::dvec3(leaf.minimumAndSpacing) + glm::dvec3(Corner(corner)) * double(leaf.minimumAndSpacing.w);
            double sum = 0; glm::dvec3 reconstructed(0.0);
            for (const auto& [probe, weight] : Weights(layout, index, point))
            {
                Check(weight > 0 && weight <= 1, "invalid physical interpolation weight");
                sum += weight;
                reconstructed += glm::dvec3(layout.Positions()[probe].positionAndSpacing) * weight;
            }
            Check(sum <= 1.000001, "boundary interpolation gained unsupported energy");
            if (std::abs(sum - 1.0) < 1e-7)
                Check(glm::length(reconstructed - point) < 0.0001, "boundary interpolation does not reproduce affine spatial fields");
        }
        std::mt19937 random(1149); std::uniform_real_distribution<float> sample(-0.05f, 1.05f);
        for (uint32_t region = 0; region < layout.Regions().size(); ++region)
        {
            const auto& volume = layout.Regions()[region];
            for (uint32_t corner = 0; corner < 8; ++corner)
            {
                const glm::vec3 point = glm::vec3(volume.volumeMinAndRootSpacing) + Corner(corner) * glm::vec3(volume.volumeSizeAndBias);
                Check(layout.LocateLeaf(region, point) == Oracle(layout, region, point), "outer boundary differs from inclusive GI volume contract");
            }
            for (uint32_t i = 0; i < 2048; ++i)
            {
                const auto point = glm::vec3(volume.volumeMinAndRootSpacing) +
                    glm::vec3(sample(random),sample(random),sample(random)) * glm::vec3(volume.volumeSizeAndBias);
                uint32_t visited;
                Check(layout.LocateLeaf(region, point, &visited) == Oracle(layout, region, point), "bounded tree lookup differs from exhaustive cell oracle");
                Check(visited <= volume.metadata.x + 1 && visited <= GIMaxLayoutDepth + 1, "query exceeded fixed depth bound");
            }
        }
    }
    void Scenarios()
    {
        GIProbePlacementSettings settings;
        const auto region = Region(); std::string error;
        VansGIProbeLayout layout; VansSceneGeometrySnapshot geometry;
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        Check(!layout.Positions().empty() && layout.Leaves().empty() && !layout.ParentCells().empty(), "empty world lost parent GI coverage");
        ValidateTopology(layout, settings.minProbeSpacing);
        ValidatePackedLayout(layout, {region});
        for (float threshold : {5.0f, 2.5f, 1.1f})
        {
            settings.parentProbeMaxSize = threshold;
            Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
            ValidateTopology(layout, settings.minProbeSpacing);
            for (const auto& cell : layout.ParentCells())
                Check(cell.minimumAndSpacing.w <= threshold, "parent record exceeds configurable maximum size");
            for (int z=0; z<9; ++z) for (int y=0; y<9; ++y) for (int x=0; x<9; ++x)
            {
                const auto point = region.volumeMin + region.volumeSize * glm::vec3(x,y,z) / 8.0f;
                const uint32_t node = layout.LocateNode(0, point);
                Check(node != GIInvalidAddress && layout.Nodes()[node].lighting.x != GIInvalidAddress,
                    "empty region has a hole in coarse GI coverage");
                Check(layout.LocateLeaf(0, point) == GIInvalidAddress, "coverage changed the original leaf miss classification");
            }
        }
        settings.parentProbeMaxSize = 5.0f;
        BuildQuery(geometry.opaque, Floor());
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        Check(layout.Stats().acceptedSplits == 0 && layout.Stats().finestSpacing == 4.0f, "flat plane was densely subdivided");
        Check(!layout.Positions().empty(), "flat receiver lost all probes");
        // 平面在 y=-9.25，实际偏移后仍在 [-12,-8] 根层。
        // 上方 [-8,-4] 根层只被旧 4m*0.35 的扩大范围保留，不服务任何平面查询。
        for (const auto& leaf : layout.Leaves())
            Check(leaf.minimumAndSpacing.y == -12.0f, "flat plane retained a root layer beyond actual sampling demand");
        const float floorBias = (std::max)(region.normalBias, settings.minProbeSpacing * 0.35f);
        for (int z = 0; z <= 32; ++z) for (int x = 0; x <= 32; ++x)
        {
            const glm::vec3 query(region.volumeMin.x + region.volumeSize.x * float(x) / 32.0f,
                -9.25f + floorBias, region.volumeMin.z + region.volumeSize.z * float(z) / 32.0f);
            const auto leaf = layout.LocateLeaf(0, query);
            Check(leaf != GIInvalidAddress, "tightened surface demand lost an actual normal-offset query");
            Check(std::any_of(layout.Leaves()[leaf].probes.begin(), layout.Leaves()[leaf].probes.end(),
                [](uint32_t address) { return address != GIInvalidAddress; }), "surface query has no retained probe support");
        }
        for (const auto& probe : layout.Positions()) Check(probe.positionAndSpacing.y > -9.25f && probe.positionAndSpacing.y < 0,
            "underground surface support or below-ground rejection failed");
        ValidateTopology(layout, settings.minProbeSpacing);
        Report("flat", layout);

        auto triangles = Floor(); AddWall(triangles); BuildQuery(geometry.opaque, triangles);
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        Check(layout.Stats().acceptedSplits > 0 && layout.Stats().finestSpacing == 0.5f && layout.Stats().coarsestSpacing == 4.0f,
            "corner refinement did not reach configured density while preserving coarse coverage");
        ValidateTopology(layout, settings.minProbeSpacing);
        Report("corner_min_0.5", layout);
        ValidatePackedLayout(layout, {region});
        const auto originalLeaves = layout.Leaves(); const auto originalPositions = layout.Positions();
        const auto originalRoots = layout.Roots();
        std::vector<VansGeometryTriangle> retessellated;
        for (const auto& t : triangles)
        {
            const glm::vec3 ab=(t.a+t.b)*0.5f, bc=(t.b+t.c)*0.5f, ca=(t.c+t.a)*0.5f;
            retessellated.push_back({t.a,ab,ca,t.normal}); retessellated.push_back({ab,t.b,bc,t.normal});
            retessellated.push_back({ca,bc,t.c,t.normal}); retessellated.push_back({ab,bc,ca,t.normal});
        }
        BuildQuery(geometry.opaque, retessellated);
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        Check(layout.Leaves().size() == originalLeaves.size() && layout.Positions().size() == originalPositions.size(),
            "triangle tessellation changed final refinement demand");
        // 精确比较同输入重建结果，包括共享物理地址，不只比较数量。
        const auto first = layout.Leaves(); const auto positions = layout.Positions();
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        for (size_t i=0; i<first.size(); ++i)
            Check(first[i].minimumAndSpacing == layout.Leaves()[i].minimumAndSpacing && first[i].probes == layout.Leaves()[i].probes
                && first[i].metadata == layout.Leaves()[i].metadata, "layout generation is not deterministic");
        for (size_t i=0; i<positions.size(); ++i)
            Check(positions[i].positionAndSpacing == layout.Positions()[i].positionAndSpacing, "shared positions are unstable");
        settings.minProbeSpacing = 0.25f;
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        Check(layout.Stats().finestSpacing == 0.25f, "minimum spacing was hard-coded to 0.5 m");
        ValidateTopology(layout, settings.minProbeSpacing);
        Report("corner_min_0.25", layout);
        settings.minProbeSpacing = 0.3f;
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        Check(std::abs(layout.Stats().finestSpacing - 0.3f) < 1e-6f && layout.Stats().coarsestSpacing <= settings.maxProbeSpacing,
            "non-power-of-two minimum did not define the refinement lattice");
        ValidateTopology(layout, settings.minProbeSpacing);
        Report("corner_min_0.3", layout);

        settings.minProbeSpacing = 0.5f;
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        const auto retainedRoots = layout.Roots();
        auto invalidRegion = region; invalidRegion.volumeSize.x = -1;
        Check(!layout.Build({invalidRegion}, settings, geometry, nullptr, error), "invalid bounds accepted");
        Check(layout.Roots() == retainedRoots, "failed build published a partial layout");
        auto uniform = region; uniform.mode = GIProbeRegionMode::RegularGrid;
        Check(!layout.Build({uniform}, settings, geometry, nullptr, error) && layout.Roots() == retainedRoots, "uniform region entered the adaptive generator");


        BuildQuery(geometry.opaque, {}); geometry.transmissionReceivers = Floor();
        Check(layout.Build({region}, settings, geometry, nullptr, error) && !layout.Positions().empty(), "transparent receivers lost GI support");
        geometry.transmissionReceivers.clear(); geometry.dynamicReceivers = {{{-1,-9,-1},{1,-7,1}}};
        Check(layout.Build({region}, settings, geometry, nullptr, error) && !layout.Positions().empty(), "dynamic receiver volume lost GI support");
        ValidateTopology(layout, settings.minProbeSpacing);

        geometry.dynamicReceivers.clear(); triangles.clear();
        const glm::vec3 boxMin(-3,-11,-3), boxMax(3,-5,3);
        AddBox(triangles, boxMin, boxMax); BuildQuery(geometry.opaque, triangles);
        Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
        for (const auto& probe : layout.Positions())
            Check(!(glm::all(glm::greaterThan(glm::vec3(probe.positionAndSpacing), boxMin)) &&
                glm::all(glm::lessThan(glm::vec3(probe.positionAndSpacing), boxMax))), "probe allocated inside a closed solid");
        ValidateTopology(layout, settings.minProbeSpacing);
        Report("solid_box", layout);

        // 多个有限物体形成面、边、角交界；不能只在贯穿体积的无限墙上证明采样上限。
        std::mt19937 sceneRandom(20260908);
        std::uniform_real_distribution<float> location(-6.0f, 3.0f), extent(0.6f, 2.5f);
        for (uint32_t scenario = 0; scenario < 8; ++scenario)
        {
            triangles = Floor();
            for (uint32_t box = 0; box < 5; ++box)
            {
                const glm::vec3 minimum(location(sceneRandom), -9.2f, location(sceneRandom));
                const glm::vec3 maximum = minimum + glm::vec3(extent(sceneRandom), extent(sceneRandom), extent(sceneRandom));
                AddBox(triangles, minimum, maximum);
            }
            BuildQuery(geometry.opaque, triangles);
            settings.minProbeSpacing = scenario % 2 ? 0.3f : 0.5f;

            Check(layout.Build({region}, settings, geometry, nullptr, error), error.c_str());
            ValidateTopology(layout, settings.minProbeSpacing);
            Report(("finite_objects_" + std::to_string(scenario)).c_str(), layout);
        }

        BuildQuery(geometry.opaque, Floor()); settings.minProbeSpacing = settings.maxProbeSpacing = 4.0f;
        auto adjacent = region; adjacent.stableId = 91; adjacent.volumeMin.x += 16; adjacent.center.x += 16;
        VansGIProbeLayout firstRegion, secondRegion;
        Check(firstRegion.Build({region}, settings, geometry, nullptr, error) && secondRegion.Build({adjacent}, settings, geometry, nullptr, error), error.c_str());
        const uint32_t combinedCount = uint32_t(firstRegion.Positions().size() + secondRegion.Positions().size());

        Check(layout.Build({region,adjacent}, settings, geometry, nullptr, error) && layout.Positions().size() == combinedCount,
            "multiple regions lost independent spatial coverage");
        ValidateTopology(layout, settings.minProbeSpacing);

        ValidatePackedLayout(layout, {region, adjacent});
        const auto positionSnapshot = layout.CapturePositionSnapshot();
        Check(positionSnapshot->positions.size() == combinedCount && positionSnapshot->regions.size() == 2 &&
            positionSnapshot->regions[0].metadata.y == region.stableId && positionSnapshot->regions[1].metadata.y == adjacent.stableId,
            "position snapshot lost physical probes or stable region ownership");
        const auto firstPosition = positionSnapshot->positions.front().positionAndSpacing;
        settings.minProbeSpacing = 0.5f;
        auto farRegion = region; farRegion.volumeMin = glm::vec3(100000000.0f);
        Check(!layout.Build({farRegion}, settings, geometry, nullptr, error) && error.find("precision") != std::string::npos,
            "layout accepted indistinguishable float positions at extreme world coordinates");
        auto disabled = region; disabled.enabled = false;
        Check(layout.Build({disabled}, settings, geometry, nullptr, error) && layout.Positions().empty() && layout.Roots().empty(),
            "disabled authored region generated probes");
        Check(layout.CapturePositionSnapshot()->positions.empty() && positionSnapshot->positions.size() == combinedCount &&
            positionSnapshot->positions.front().positionAndSpacing == firstPosition,
            "layout replacement invalidated a retained immutable position snapshot");
        auto largeRegion=region; largeRegion.volumeSize=glm::vec3(160,80,160);
        largeRegion.center=largeRegion.volumeMin+largeRegion.volumeSize*.5f;
        GIProbePlacementSettings largeSettings; largeSettings.minProbeSpacing=largeSettings.maxProbeSpacing=2;
        largeSettings.parentProbeMaxSize=2;
        VansGIProbeLayout largeLayout; VansSceneGeometrySnapshot emptyGeometry;
        Check(largeLayout.Build({largeRegion},largeSettings,emptyGeometry,nullptr,error),error.c_str());
        Check(largeLayout.Positions().size()>65536,"Spatial coverage is still truncated by the old probe count");
        std::cout << "[GIProbeLayout] position snapshot: stable region IDs, physical positions and retained lifetime PASS\n";
    }
}

bool TestGIProbeLayoutContract()
{
    try { ValidateFixedPool(); ValidateWorldHierarchy(); ValidateFixedWorldLayoutCache(); ValidateStrictFrustum(); ValidateSupportFrustum(); ValidateClipmap(); ValidateAtlasResidency(); ValidateScrollingGrid(); Scenarios(); ValidateResourceInvalidation(); std::cout << "[GIProbeLayout] PASS: clipmap addressing, adaptive spacing, bounded lookup, balance, demand, shared corners, GPU packing, resource invalidation and atomic failure\n"; return true; }
    catch (const std::exception& error) { std::cerr << "[GIProbeLayout] FAIL: " << error.what() << '\n'; return false; }
}
