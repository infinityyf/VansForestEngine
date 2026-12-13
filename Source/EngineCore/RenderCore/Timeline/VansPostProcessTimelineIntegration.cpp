#include "VansPostProcessTimelineIntegration.h"
#include "../../PostProcessCore/VansPostProcessCompositor.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../TimelineRuntime/VansTimelineEvaluator.h"
#include "../../TimelineRuntime/VansTimelineModuleApplierState.h"
#include "../../TimelineRuntime/VansTimelineSampleExtension.h"
#include "../../Util/VansLog.h"
#include "../../SceneRuntime/VansRuntimeWorld.h"
#include "../../SceneRuntime/Transform/VansTransformStore.h"
#include <algorithm>
#include <type_traits>
#include <vector>

namespace VansGraphics
{
namespace
{
float Number(const Vans::VansTimelineValue& value,float fallback)
{
    return std::visit([&](const auto& v)->float
    {
        using T=std::decay_t<decltype(v)>;
        if constexpr(std::is_arithmetic_v<T>)return static_cast<float>(v);
        else return fallback;
    },value);
}
struct PostProcessRestoreState
{
    Vans::VansTimelineWriterHandle writer;
    std::uint64_t token=0;
    std::string owner;
};
class FadeTimelineApplier final:public Vans::IVansTimelineOutputApplier
{
public:
    FadeTimelineApplier(VansPostProcessCompositor& compositor,const Vans::VansRuntimeWorld& world,
        const Vans::VansAssetObjectRepository& repository):m_Compositor(compositor),m_World(world),m_Repository(repository){}
    Vans::VansTimelineOutputTypeId OutputType()const override
    {return Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(std::string(Vans::TimelineNames::FadePostProcess)+".Output");}
    std::string_view StableName()const override{return "Render.FadePostProcessTimelineApplier";}
    std::uint32_t PayloadSize()const override{return sizeof(Vans::VansTimelineSampleOutput);}
    std::uint32_t PayloadAlignment()const override{return alignof(Vans::VansTimelineSampleOutput);}
    Vans::VansTimelineApplyResult Apply(const Vans::VansTimelineApplyContext& context,
        const Vans::VansResolvedTimelineTarget&,Vans::VansTimelineOutputPayloadView view)override
    {
        const auto* sample=view.As<Vans::VansTimelineSampleOutput>();
        if(!sample||!sample->active||!context.section)return {Vans::VansTimelineApplyStatus::Ignored};
        const Vans::VansTimelineCompiledDataReader reader(context.timeline.CompiledBytes(),context.timeline.CompiledValues());
        const auto* modeValue=reader.ValueAt(context.section->extensionData,0);
        const auto* mode=modeValue?std::get_if<std::string>(modeValue):nullptr;
        const bool fade=!mode||*mode=="Fade";
        float weight=static_cast<float>(sample->weight);
        for(const auto& channel:context.section->channels)if(channel.name=="weight")
            if(const auto v=Vans::VansTimelineEvaluator::SampleChannel(channel,sample->localTick))weight*=Number(*v,1.0f);
        weight=std::clamp(weight,0.0f,1.0f);
        std::array<float,4> color{0,0,0,weight};
        std::shared_ptr<const VansPostProcessProfile> target;
        if(fade)
        {
            for(const auto& channel:context.section->channels)if(channel.name!="weight")
                return {Vans::VansTimelineApplyStatus::Failed,{},"PostProcess field channels require PostProcess mode"};
            if(const auto* v=reader.ValueAt(context.section->extensionData,1))
                if(const auto* c=std::get_if<Vans::VansTimelineColorLinear>(v))
                    for(int i=0;i<3;++i)color[i]=static_cast<float>(c->value[i]);
        }
        else
        {
            Vans::VansAssetGuid guid;
            if(!Vans::VansAssetGuid::TryParse(context.section->assetGuid,guid))
                return {Vans::VansTimelineApplyStatus::Failed,{},"PostProcess profile GUID is invalid"};
            target=m_Repository.ResolveLatest<VansPostProcessProfile>(guid);
            if(!target)return {Vans::VansTimelineApplyStatus::Failed,{},"PostProcess profile memory snapshot is unavailable"};
        }
        std::string error;
        VansPostProcessPatch patch;
        if(!fade)
        {
            auto animated=*target;
            for(const auto& channel:context.section->channels)
            {
                if(channel.name=="weight")continue;
                const auto& fields=VansPostProcessFields();
                auto field=std::find_if(fields.begin(),fields.end(),[&](const auto& f)
                    {return channel.name==std::string(f.section)+"."+f.key;});
                if(field==fields.end())return {Vans::VansTimelineApplyStatus::Failed,{},"Unknown PostProcess field channel"};
                if(const auto v=Vans::VansTimelineEvaluator::SampleChannel(channel,sample->localTick))
                    if(!field->Write(animated,Number(*v,0.0f)))
                        return {Vans::VansTimelineApplyStatus::Failed,{},"PostProcess channel must target a floating-point field"};
            }
            patch=VansFullPostProcessPatch(animated);
            if(const auto* v=reader.ValueAt(context.section->extensionData,2))
                if(const auto* binding=std::get_if<std::string>(v);binding && !binding->empty())
                {
                    if(!context.bindings)return {Vans::VansTimelineApplyStatus::Failed,{},"Focus binding context unavailable"};
                    const auto* focus=context.bindings->Find(Vans::VansMakeStableId<Vans::VansTimelineBindingTag>(*binding),
                        context.timeline,*context.diagnostics);
                    const auto* transforms=m_World.FindStorage<Vans::VansRuntimeTransformComponent>(Vans::VansRuntimeComponentType_Transform);
                    const auto handle=focus?m_World.FindComponentOwnedBy(focus->entity,Vans::VansRuntimeComponentType_Transform):Vans::VansComponentHandle{};
                    const auto* transform=transforms?transforms->Get(handle):nullptr;
                    if(!transform || !Vans::VansTransformStore::IsAllocated(transform->transformStoreId))
                        return {Vans::VansTimelineApplyStatus::Failed,{},"Focus target Transform unavailable"};
                    patch.focusTargetWorld=glm::vec3(Vans::VansTransformStore::Read(transform->transformStoreId).GetModelMatrix()[3]);
                }
        }
        auto [restore,state]=m_State.Acquire(context.writer,[&]
        {
            PostProcessRestoreState s;s.writer=context.writer;s.owner="Timeline.PostProcess."+std::to_string(++m_OwnerSerial);
            if(m_Compositor.Begin(s.owner,0,s.token,error))m_Owned.push_back({s.owner,s.token});
            return s;
        });
        if(!state->token){m_State.Release(restore);return {Vans::VansTimelineApplyStatus::Failed,{},error};}
        const bool applied=fade?m_Compositor.UpdateFade(state->owner,state->token,color,error):
            m_Compositor.Update(state->owner,state->token,std::move(patch),weight,error);
        if(!applied)return {Vans::VansTimelineApplyStatus::Failed,{},error};
        const Vans::VansTimelineResourceId resource{Vans::VansStableHash64("Render.PostProcess"),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&m_Compositor))};
        return {Vans::VansTimelineApplyStatus::Applied,{restore,{},{},resource}};
    }
    bool Restore(Vans::VansTimelineRestoreToken token)override
    {
        auto* state=m_State.Resolve(token.handle);if(!state)return false;
        std::string error;
        if(!m_Compositor.Release(state->owner,state->token,error)){VANS_LOG_ERROR(error);return false;}
        const auto released=state->token;
        m_Owned.erase(std::remove_if(m_Owned.begin(),m_Owned.end(),[&](const auto& v){return v.second==released;}),m_Owned.end());
        return m_State.Release(token.handle);
    }
    void ReleaseWriter(Vans::VansTimelineWriterHandle writer)override{m_State.ReleaseWriter(writer);}
    void ReleaseAll()override
    {
        for(const auto& v:m_Owned){std::string error;if(!m_Compositor.Release(v.first,v.second,error))VANS_LOG_ERROR(error);}
        m_Owned.clear();m_State.Clear();
    }
private:
    VansPostProcessCompositor& m_Compositor;
    const Vans::VansRuntimeWorld& m_World;
    const Vans::VansAssetObjectRepository& m_Repository;
    Vans::VansTimelineModuleApplierState<PostProcessRestoreState> m_State;
    std::vector<std::pair<std::string,std::uint64_t>> m_Owned;
    std::uint64_t m_OwnerSerial=0;
};
}
bool VansRegisterPostProcessTimelineExtensions(Vans::VansTimelineTrackExtensionRegistry& registry,std::string& error)
{
    using F=Vans::VansTimelineValueType;
    using Channel=decltype(Vans::VansMakeTimelineChannelSchema("weight",F::Float));
    std::vector<Channel> channels{Vans::VansMakeTimelineChannelSchema("weight",F::Float)};
    for(const auto& field:VansPostProcessFields())
        if(std::holds_alternative<float VansPostProcessProfile::*>(field.member))
            channels.push_back(Vans::VansMakeTimelineChannelSchema(std::string(field.section)+"."+field.key,F::Float));
    auto descriptor=Vans::VansMakeTimelineSampleExtension(Vans::TimelineNames::FadePostProcess,"Fade / Post Process","Cinematic",
        Vans::VansTimelineEvaluationPhase::PostScript,Vans::VansTimelineBindingRequirement::None,
        Vans::VansTimelineContinuousTrackFlags(),
        {{Vans::VansMakeTimelineSourceField("mode",F::Enum,std::string("Fade"),false,{"Fade","PostProcess"}),
            Vans::VansMakeTimelineSourceField("color",F::ColorLinear,Vans::VansTimelineColorLinear{}),
            Vans::VansMakeTimelineSourceField("focusBindingId",F::String,std::string())},
            std::move(channels),false,false});
    descriptor.sectionAssetKind="PostProcessProfile";return registry.Register(std::move(descriptor),error);
}
bool VansRegisterPostProcessTimelineIntegration(VansPostProcessCompositor& compositor,
    const Vans::VansRuntimeWorld& world,const Vans::VansAssetObjectRepository& repository,
    Vans::VansTimelineApplierRegistry& registry,std::string& error)
{return registry.Register(std::make_shared<FadeTimelineApplier>(compositor,world,repository),error);}
}
