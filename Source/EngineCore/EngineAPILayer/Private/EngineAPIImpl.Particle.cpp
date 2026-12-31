#include "EngineAPIImpl.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../ParticleCore/Authoring/VansParticleGraphProgram.h"
#include "../../ParticleCore/Serialization/VansParticleAssetJsonCodec.h"
#include "../../ParticleCore/Serialization/VansParticleEmitterJsonCodec.h"
#include "../../ParticleCore/VansParticleManager.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/Particles/VansParticleScenePreview.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../IOCore/VansReadFile.h"
#include <stb_image.h>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <chrono>
#include <cmath>

namespace Vans::EditorAPI
{
namespace
{
using namespace VansGraphics;

// A material swatch uses the project source, even when there is no scene
// component. Keep just two reduced atlases and one view for this editor tab.
struct ParticleSwatch
{
    struct Atlas
    {
        std::filesystem::path path;
        uint64_t hash=0,meta=0,generation=0;
        int width=0,height=0;
        bool linear=false;
        std::vector<glm::u8vec4> data;

        bool Load(const std::string& id,bool& changed)
        {
            VansAssetGuid guid;
            const auto* database=VansProjectManager::Get().GetAssetDatabase();
            if (!database || !VansAssetGuid::TryParse(id,guid)) return false;
            const auto record=database->Find(guid);
            if (!record || record->type!=VansAssetType::Texture || record->state==VansAssetState::Missing) return false;
            if (path==record->sourcePath && hash==record->sourceHash && meta==record->metaHash &&
                generation==record->generation) return !data.empty();
            changed=true;
            path=record->sourcePath;
            hash=record->sourceHash;
            meta=record->metaHash;
            generation=record->generation;
            linear=record->textureImport.linear;
            data.clear();
            std::string raw;
            if (VansReadAll(path,raw,128u<<20) || raw.empty()) return false;
            const auto* bytes=reinterpret_cast<const stbi_uc*>(raw.data());
            int w,h,n;
            if (!stbi_info_from_memory(bytes,int(raw.size()),&w,&h,&n) || w<=0 || h<=0 ||
                uint64_t(w)*h>4096u*4096u) return false;
            std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(bytes,int(raw.size()),&w,&h,&n,4),stbi_image_free);
            if (!pixels) return false;
            width=std::min(1024,w);
            height=std::min(1024,h);
            data.resize(size_t(width)*height);
            for (int y=0;y<height;++y)
                for (int x=0;x<width;++x)
                {
                    const int sx=(2*x+1)*w/(2*width),sy=(2*y+1)*h/(2*height);
                    const auto* p=pixels.get()+4*(sy*w+sx);
                    data[y*width+x]={p[0],p[1],p[2],p[3]};
                }
            return true;
        }
        glm::vec4 Sample(float u,float v) const
        {
            glm::vec4 c=glm::vec4(data[std::min(height-1,int(v*height))*width+std::min(width-1,int(u*width))])/255.f;
            if (!linear) for (int i=0;i<3;++i)
                c[i]=c[i]<=.04045f ? c[i]/12.92f : std::pow((c[i]+.055f)/1.055f,2.4f);
            return c;
        }
    } positive,negative;
    ParticlePreviewMaterial image;
    uint64_t lastRevision=0;
    int lastOutput=-1,lastFrame=-1;
    glm::vec3 lastLight{},lastTint{};

    const ParticlePreviewMaterial& Render(const VansParticleAsset* asset,uint64_t revision,uint32_t solo,
                                         int index,int frame,glm::vec3 light,glm::vec3 tint)
    {
        int count=0;
        const VansParticleRendererConfig* selected=nullptr;
        std::string label;
        if (asset) for (const auto& e:asset->m_Emitters)
        {
            if (solo && e->m_NodeId!=solo) continue;
            for (const auto& out:e->m_Outputs)
            {
                if (!out.m_Enabled || out.m_Type==VansParticleRendererType::Light || out.m_Type==VansParticleRendererType::Volume) continue;
                if (!selected || count==index) { selected=&out; label=e->m_Name; }
                ++count;
            }
        }
        image.outputs=count;
        image.name=label;
        if (!selected)
        {
            image.rgba.clear();
            image.message=u8"没有可预览的表面输出";
            return image;
        }
        const auto& out=*selected;
        const auto& s=out.m_SixWayLighting;
        image.sixWay=out.m_LightingMode==VansParticleLightingMode::SixWayLit;
        const int columns=out.m_SpriteSheetEnabled ? out.m_SpriteColumns : 1;
        const int rows=out.m_SpriteSheetEnabled ? out.m_SpriteRows : 1;
        image.frames=columns*rows;
        frame=std::clamp(frame,0,image.frames-1);
        bool changed=false;
        if (!positive.Load(image.sixWay ? s.m_PositiveAxesTextureGuid : out.m_TextureGuid,changed) ||
            (image.sixWay && !negative.Load(s.m_NegativeAxesTextureGuid,changed)))
        {
            image.rgba.clear();
            image.message=u8"未找到可读的项目贴图，支持最多 1677 万像素的源图";
            return image;
        }
        if (!changed && !image.rgba.empty() && lastRevision==revision && lastOutput==index &&
            lastFrame==frame && lastLight==light && lastTint==tint) return image;
        lastRevision=revision; lastOutput=index; lastFrame=frame; lastLight=light; lastTint=tint;
        image.message=image.sixWay || out.m_LightingMode==VansParticleLightingMode::UnlitFlipbook ?
            "" : u8"仅显示输入贴图。请在场景预览中检查完整着色器。";
        constexpr int dim=ParticlePreviewMaterial::Resolution;
        image.rgba.resize(dim*dim);
        light=glm::length(light)>1.e-5f ? glm::normalize(light) : glm::vec3(0,0,-1);
        tint=glm::max(tint,glm::vec3(0));
        const auto density=glm::vec3(1)+glm::log2(glm::clamp(tint,1.e-5f,1.f))/std::log2(.2f);
        for (int y=0;y<dim;++y)
            for (int x=0;x<dim;++x)
            {
                const float u=(frame%columns+(x+.5f)/dim)/columns,v=(frame/columns+(y+.5f)/dim)/rows;
                const auto a=positive.Sample(u,v);
                glm::vec3 rgb=glm::vec3(a)*tint;
                if (image.sixWay)
                {
                    const auto b=negative.Sample(u,v);
                    const float scale=s.m_PremultipliedAxes ? 1.f/std::max(a.a,1.e-5f) : 1.f;
                    const auto decode=[&](glm::vec3 c) {
                        return glm::clamp((c*scale-s.m_LightmapRemapMin)/(s.m_LightmapRemapMax-s.m_LightmapRemapMin),0.f,1.f);
                    };
                    const auto p=decode(glm::vec3(a)),n=decode(glm::vec3(b));
                    const float direct=glm::dot(light*light,glm::mix(n,p,glm::greaterThanEqual(light,glm::vec3(0))));
                    const auto optical=[&](float t) {
                        return glm::mix(tint*t,glm::pow(glm::vec3(t),density)*glm::max(tint,glm::vec3(1)),
                                        glm::clamp(s.m_AbsorptionStrength,0.f,1.f));
                    };
                    rgb=optical(direct)*(4.f*s.m_LightIntensity)+
                        optical(glm::dot(p+n,glm::vec3(1.f/6.f)))*s.m_AmbientIntensity+b.a*tint*s.m_EmissiveIntensity;
                }
                const auto bg=glm::vec3(((x/12+y/12)%2) ? .105f : .045f);
                rgb=glm::mix(bg,rgb/(1.f+rgb),a.a);
                image.rgba[y*dim+x]=glm::packUnorm4x8(glm::vec4(glm::pow(rgb,glm::vec3(1.f/2.2f)),1));
            }
        return image;
    }
};

class VansParticlePreviewSession final : public IParticlePreviewSession
{
public:
    bool Compile(const VansSerializedValue& document, std::string& error, std::uint32_t soloEmitter) override
    {
        error.clear();
        const auto start = std::chrono::steady_clock::now();
        auto source = document;
        // 画布平移、折叠和分组均不改变模拟，不能因此清空正在预览的粒子。
        if (auto* graph = FindObjectField(source, "graph"))
            EraseSerializedObjectField(*graph, "layout");
        if (m_Manager && soloEmitter==m_Solo && SerializedValuesEqual(source, m_Source)) return true;

        auto asset = std::make_shared<VansParticleAsset>();
        if (!VansParticleAssetJsonCodec::Decode(document,"ParticlePreview.particle",*asset,error,&m_Cache)) return false;

        // Compare the bound definitions, not the graph text. Only render-owned
        // inputs are safe to change under a running simulation or pending seek.
        uint32_t reused=0;
        auto key=VansSerializedValue::Array({});
        const auto* global=FindObjectField(source,"global");
        key.arrayItems.push_back(global ? *global : VansSerializedValue{});
        for (size_t i=0;i<asset->m_Emitters.size();++i)
        {
            const auto& emitter=asset->m_Emitters[i];
            if (m_RenderAsset && i<m_RenderAsset->m_Emitters.size() && emitter==m_RenderAsset->m_Emitters[i])
            {
                ++reused;
                key.arrayItems.push_back(m_SimulationKey.arrayItems[i+1]);
                continue;
            }
            auto definition=VansParticleEmitterJsonCodec::EncodeEmitter(*emitter);
            if (auto* outputs=FindObjectField(definition,"outputs"))
                for (auto& output:outputs->arrayItems)
                    for (const auto* field:{"sixWayLighting","projectShader","textureGuid","meshGuid","meshPbr","meshRoughness","meshMetallic"})
                        EraseSerializedObjectField(output,field);
            key.arrayItems.push_back(std::move(definition));
        }
        const auto publish=[&] {
            m_Source=std::move(source);
            m_SimulationKey=std::move(key);
            m_RenderAsset=asset;
            m_Frame.reusedEmitters=reused;
            const auto* runtime=m_Manager->Resolve(m_Instance);
            m_Frame.emitters.clear();
            for (size_t i=0;i<asset->m_Emitters.size();++i)
            {
                const auto& e=*asset->m_Emitters[i];
                const auto* live=runtime->GetEmitter(i);
                auto& view=m_Frame.emitters.emplace_back();
                view.name=e.m_Name;
                view.nodeId=e.m_NodeId;
                view.alive=live ? live->AliveCount() : 0;
                view.capacity=e.m_MaxParticles;
                view.gpu=live && live->UsesGpuBatches();
                for (const auto& o:e.m_Outputs) if (o.m_Enabled)
                {
                    ++view.outputs;
                    if (o.m_RenderSortMode==VansParticleRenderSortMode::ByDistance) ++view.sorted;
                }
                if (!view.gpu)
                {
                    view.backendHint=e.GpuRestriction();
                    if (view.backendHint.empty())
                        view.backendHint=e.m_Backend==VansParticleBackend::Auto
                            ? u8"自动选择 CPU。当前发射量低于 GPU 批处理阈值。"
                            : u8"已选择 CPU。此组合支持 GPU 批处理。";
                }
            }
            m_Frame.bindings=asset->m_Graph ? uint32_t(asset->m_Graph->BindingCount()) : 0;
            m_Frame.expressions=asset->m_Graph ? uint32_t(asset->m_Graph->ExpressionCount()) : 0;
            m_Frame.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        };
        if (m_Manager && soloEmitter==m_Solo && SerializedValuesEqual(key,m_SimulationKey))
        {
            ++m_Frame.revision;
            m_Frame.continued=true;
            m_Link.reset();
            publish();
            return true;
        }

        // 独显也是本地运行时命令。保留编译产物只读，播放与预热前提交。
        auto manager = std::make_unique<VansParticleManager>();
        auto instance = manager->Create(asset);
        if (instance.IsValid()) manager->SetOwnerWorldTransform(instance,glm::translate(glm::mat4(1),m_Position));
        if (soloEmitter)
        {
            bool found=false;
            for (uint32_t i=0; i<asset->m_Emitters.size(); ++i)
            {
                const bool active=asset->m_Emitters[i]->m_NodeId==soloEmitter;
                found |= active;
                if (!manager->Queue(instance,VansParticleControl::EmitterEnabled,active ? 1.f : 0.f,i))
                {
                    error="Could not apply preview visibility.";
                    return false;
                }
            }
            if (!found)
            {
                error="Preview solo emitter no longer exists.";
                return false;
            }
        }
        if (!instance.IsValid() || !manager->Queue(instance, VansParticleControl::Seed, 0, 137) ||
            !manager->Queue(instance, VansParticleControl::Play) ||
            !manager->Queue(instance, VansParticleControl::EmitInitialFrame))
        {
            error = "Cannot start particle preview. Check instance and point capacity.";
            return false;
        }
        const auto revision = m_Frame.revision + 1;
        m_Solo = soloEmitter;
        m_Link.reset();
        m_Manager = std::move(manager);
        m_Instance = instance;
        m_Frame = {};
        m_Frame.revision = revision;
        m_Frame.capacity = m_Manager->PointCapacity();
        m_Frame.duration = asset->m_Duration;
        for (const auto& emitter : asset->m_Emitters)
        {
            if (!emitter || (soloEmitter ? emitter->m_NodeId!=soloEmitter : !emitter->m_Enabled)) continue;
            const auto& spawn=emitter->m_SpawnConfig;
            if (spawn.m_Type==VansSpawnType::Event &&
                std::find(m_Frame.events.begin(),m_Frame.events.end(),spawn.m_EventName)==m_Frame.events.end())
                m_Frame.events.push_back(spawn.m_EventName);
        }
        publish();
        return Tick(ParticlePreviewAction::Hold, 0.f, error);
    }

    const ParticlePreviewMaterial& Material(int output,int frame,Vec3 light,Vec3 tint) override
    {
        return m_Swatch.Render(m_RenderAsset.get(),m_Frame.revision,m_Solo,output,frame,
            {light.x,light.y,light.z},{tint.x,tint.y,tint.z});
    }

    bool SendEvent(const std::string& name, std::string& error) override
    {
        if (!m_Manager || m_Frame.pending || !m_Manager->SendEvent(m_Instance,name))
        {
            error="Unknown particle event or preview is seeking.";
            return false;
        }
        return Tick(ParticlePreviewAction::Hold,0.f,error);
    }

    bool Tick(ParticlePreviewAction action, float seconds, std::string& error) override
    {
        error.clear();
        if (!m_Manager || !std::isfinite(seconds) || seconds < 0)
        {
            error = "Particle preview requires a compiled effect and finite nonnegative time.";
            return false;
        }
        if (action == ParticlePreviewAction::Seek && seconds > 0)
        {
            if (!m_Manager->Queue(m_Instance, VansParticleControl::Seek, seconds))
            {
                error = "The preview cannot seek this source or time. Seek supports up to 300 seconds.";
                return false;
            }
        }
        if (action == ParticlePreviewAction::Restart || (action == ParticlePreviewAction::Seek && seconds == 0))
        {
            if (!m_Manager->Queue(m_Instance, VansParticleControl::Restart) ||
                !m_Manager->Queue(m_Instance, VansParticleControl::EmitInitialFrame))
            {
                error = "Particle preview rejected restart.";
                return false;
            }
        }
        if (m_Link && (action==ParticlePreviewAction::Restart || action==ParticlePreviewAction::Seek))
            m_Link->generation=NextGeneration();
        const bool advance = action == ParticlePreviewAction::Advance && !m_Frame.pending;
        m_Manager->SetSimulationFrozen(!advance);
        if (!m_Manager->TickMainThread(advance ? seconds : 0.f)) return true;
        m_Manager->WaitForUpdateAndSwap();
        m_Frame.pending = m_Manager->PendingResimulations() != 0;
        m_Frame.simulationMs = m_Manager->SimulationMilliseconds() + m_Manager->ResimulationMilliseconds();
        if (m_Frame.pending) return true;
        const auto& runtime = *m_Manager->Resolve(m_Instance);
        m_Frame.alive = runtime.AliveInstanceCount();
        for (size_t i=0;i<m_Frame.emitters.size();++i)
            if (const auto* live=runtime.GetEmitter(i)) m_Frame.emitters[i].alive=live->AliveCount();
        m_Frame.seconds = runtime.GetPlayTime();
        m_Frame.finished = runtime.IsFinished();
        if (m_Link) m_Link->data = runtime.ShareFrame();
        const auto& frame = runtime.GetFrameData();
        m_Frame.outputs = static_cast<uint32_t>(frame.outputs.size());
        // 点位诊断有独立上限，不改变模拟容量或被发布的实例。
        auto& points = m_Frame.points;
        points.clear();
        constexpr size_t limit = 4096;
        for (const auto& p : frame.instances)
        {
            if (points.size() == limit) break;
            auto& x = p.m_WorldPosition;
            auto& c = p.m_Color;
            points.push_back({{x.x,x.y,x.z},p.m_Size,c.r,c.g,c.b,c.a});
        }
        for (const auto& batch:frame.gpuBatches)
        {
            for (size_t i=0;points.size()<limit && i<batch.page->records.size();++i)
            {
                if (!batch.Visible(i)) continue;
                const auto p=batch.Sample(i);
                const auto& x=p.m_WorldPosition;
                const auto& c=p.m_Color;
                points.push_back({{x.x,x.y,x.z},p.m_Size,c.r,c.g,c.b,c.a});
            }
            if (points.size()==limit) break;
        }
        for (const auto& p : frame.medium)
        {
            if (points.size() == limit) break;
            const auto& x = p.m_WorldPositionRadius;
            const auto& c = p.m_ScatteringAlbedoExtinction;
            points.push_back({{x.x,x.y,x.z},2*x.w,c.r,c.g,c.b,0.4f});
        }
        for (const auto& strip : frame.ribbons)
        {
            if (points.size() == limit) break;
            for (const auto& p : strip.points)
            {
                if (points.size() == limit) break;
                const auto& c = p.color;
                points.push_back({{p.position.x,p.position.y,p.position.z},p.width,c.r,c.g,c.b,c.a});
            }
        }
        return true;
    }

    bool Present(VansScene* scene, bool enabled, Vec3 position, bool solo, std::string& error)
    {
        error.clear();
        if (!enabled) { m_Link.reset(); return true; }
        if (!m_Manager || !scene || scene->GetLoadMode()!=VansSceneLoadMode::Editor)
        {
            error=u8"场景对照需要已编译的粒子图和处于编辑模式的场景。";
            return false;
        }
        const glm::vec3 p(position.x,position.y,position.z);
        const auto& runtime=*m_Manager->Resolve(m_Instance);
        const auto& asset=m_RenderAsset;
        if (!m_Link)
        {
            for (const auto& id:asset->TextureDependencies())
                if (!scene->FindTextureAssetByGuid(id.ToString()))
                {
                    error=u8"场景尚未加载粒子贴图 "+id.ToString();
                    return false;
                }
            for (const auto& id:asset->MeshDependencies())
                if (!scene->FindMeshAsset(id.ToString()))
                {
                    error=u8"场景尚未加载粒子网格 "+id.ToString();
                    return false;
                }
        }
        if (p!=m_Position)
        {
            if (!m_Manager->SetOwnerWorldTransform(m_Instance,glm::translate(glm::mat4(1),p)))
            {
                error=u8"无效的预览位置。";
                return false;
            }
            m_Position=p;
            if (!Tick(ParticlePreviewAction::Restart,0,error)) return false;
        }
        if (!m_Link)
        {
            m_Link=std::make_shared<VansParticleScenePreview>();
            m_Link->generation=NextGeneration();
        }
        m_Link->asset=asset;
        m_Link->data=runtime.ShareFrame();
        m_Link->volume=runtime.HasVolumetricInjectionEnabled();
        m_Link->solo=solo;
        scene->AttachParticlePreview(m_Link);
        return true;
    }

    const ParticlePreviewSnapshot& Snapshot() const override { return m_Frame; }

private:
    static uint32_t NextGeneration()
    {
        static uint32_t generation=0;
        if (++generation==0) ++generation;
        return generation;
    }
    glm::vec3 m_Position{0.f};
    std::shared_ptr<VansParticleScenePreview> m_Link;
    std::uint32_t m_Solo = 0;
    VansParticleAssetJsonCodec::Cache m_Cache;
    std::shared_ptr<const VansParticleAsset> m_RenderAsset;
    VansSerializedValue m_Source,m_SimulationKey;
    std::unique_ptr<VansParticleManager> m_Manager;
    VansGenerationHandle m_Instance;
    ParticlePreviewSnapshot m_Frame;
    ParticleSwatch m_Swatch;
};
}

bool EngineAPIImpl::SetParticleScenePreview(IParticlePreviewSession& preview, bool enabled, Vec3 position,
    bool solo, std::string& error)
{
    auto* session=dynamic_cast<VansParticlePreviewSession*>(&preview);
    if (!session) { error="Invalid particle preview."; return false; }
    auto* scene=enabled && IsRuntimeSceneReady() && !IsRuntimeSceneSwitching()
        ? static_cast<VansScene*>(m_Scene) : nullptr;
    return session->Present(scene,enabled,position,solo,error);
}

std::unique_ptr<IParticlePreviewSession> EngineAPIImpl::CreateParticlePreview() const
{
    return std::make_unique<VansParticlePreviewSession>();
}
}
