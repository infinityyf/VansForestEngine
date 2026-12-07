#pragma once
#include "../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "VansEditorAutomationGIMetrics.h"
#include "../RenderCore/VansRenderFrame.h"
#include "../RenderCore/VansRenderProfileCapture.h"
#include "../RenderCore/VansRenderSystem.h"
#include "../RenderCore/VansGraphicsDevice.h"
#include "../Util/VansFileFingerprint.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../Util/VansLog.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace VansGraphics
{
// 仅用于显式原生 QA；通过公开 API 修改 runtime Point/Spot intensity。
// 作者状态、帧提交与 GPU 退休仍由既有 owner 管理。
class VansEditorAutomationGIEvents final
{
    using Json=nlohmann::json;
    using API=Vans::EditorAPI::IEngineEditorAPI;
    using LightKind=Vans::EditorAPI::PunctualShadowLightKind;
    struct Event
    {
        uint64_t after=0;std::string guid;LightKind kind=LightKind::Point;bool restore=false,applied=false;float intensity=0;
        uint64_t firstInputPacket=0,applyObservedProbe=0,applyObservedConsumer=0,firstPostProbe=0,firstPostConsumer=0;
        bool applyObservedProbeAvailable=false,applyObservedConsumerAvailable=false;
        bool firstPostProbeAvailable=false,firstPostConsumerAvailable=false;
    };
    struct Capture { uint64_t after=0;bool display=false,views=false; };
    struct Light
    {
        std::string guid;LightKind kind=LightKind::Point;uint32_t stableLightId=0;
        float original=0,expected=0,requiredOriginal=0;bool modified=false,requireOriginal=false;uint64_t originalPacket=0;
    };
    class ViewsRead final : public IVansRenderThreadTransaction
    {
    public:
        ViewsRead(std::string path,std::string& error):m_Path(std::move(path)),m_Error(error){}
        bool Execute(VansGraphicsDevice& backend) override {return backend.CaptureGIViews(m_Path,m_Error);}
    private:std::string m_Path;std::string& m_Error;
    };
public:
    struct Input
    {
        struct LightValue {LightKind kind=LightKind::Point;uint32_t stableLightId=0,index=UINT32_MAX;float intensity=0;};
        uint64_t sceneEpoch=0;VansGIMode giMode=VansGIMode::ClipmapDDGI;
        std::array<LightValue,4> lights{};size_t lightCount=0;bool available=true;
    };
    static std::unique_ptr<VansEditorAutomationGIEvents> FromEnvironment(API& api)
    {
        const char* plan=std::getenv("FORESTENGINE_AUTOMATION_GI_EVENT_PLAN");
        if(!plan || !*plan)return {};
        const char* output=std::getenv("FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT");
        if(!output || !*output)throw std::runtime_error("GI events require an explicit owned output directory");
        return std::unique_ptr<VansEditorAutomationGIEvents>(new VansEditorAutomationGIEvents(api,plan,output));
    }
    bool RequiresPlay() const {return m_Play;}
    bool Finished() const {return m_Complete || m_Failed;}
    bool Started() const {return m_Started;}
    void Ready(bool ready,const std::string& scope,const std::string& scenePath)
    {
        if(Finished())return;
        // 先确认所有权再执行可抛异常的查询，避免把已就绪的替换场景
        // 当成原场景交给失败恢复。
        if(m_Started && (!ready || scope!=m_Scope))
        {Cancel("Runtime scene/mode/authoring scope changed",scope==m_Scope && ready);return;}
        if(ready && m_API.GetGISettings().mode!=m_ExpectedGIMode)throw std::runtime_error("Loaded GI mode differs from the explicit event plan");
        if(!m_Started)
        {
            if(!ready)return;
            m_Started=true;m_Scope=scope;m_ScenePath=scenePath;m_ScopeValid=true;m_Start=Clock::now();
            VANS_LOG("[GIEvents] Scene ready; accepted-submission event observation begins");
            Write({{"kind","sceneReady"},{"acceptedCount",0},{"scope",scope}});
            if(m_CaptureGeometry)
            {
                Json groups=Json::array();
                for(const auto& group:m_API.BuildRuntimeMultiMeshExpansionSnapshot())
                {
                    Json children=Json::array();
                    for(const auto& child:group.children)
                        children.push_back({{"submeshIndex",child.submeshIndex},{"materialGuid",child.materialGuid},
                            {"enabled",child.enabled},{"rayTracingRequested",child.rayTracingRequested},
                            {"meshSupportsRayTracing",child.meshSupportsRayTracing},{"blasAvailable",child.blasAvailable},
                            {"rayTracingGeometryMember",child.rayTracingGeometryMember}});
                    groups.push_back({{"entityGuid",group.parentEntityGuid},{"name",group.parentName},{"children",std::move(children)}});
                }
                std::ofstream capture(m_Output/"geometry_participation.json");
                capture<<groups.dump(2);if(!capture)throw std::runtime_error("Geometry participation capture failed");
            }
            Observe();return;
        }
        Observe();
    }
    void BeforeMaintenance()
    {
        if(m_Started && !Finished())Cancel("Scene/project maintenance requested",true);
    }
    Input CaptureInput(const VansRenderFramePacket& frame) const
    {
        Input result;result.sceneEpoch=frame.Scene().sceneEpoch;result.giMode=frame.Scene().gi.settings.mode;
        try
        {
            for(const auto& item:m_Lights)
            {
                const auto& light=item.second;uint32_t id=0,currentIndex=UINT32_MAX;
                if(!m_API.TryGetRuntimePunctualLightBinding(light.guid,light.kind,id,currentIndex) ||
                    (light.stableLightId && id!=light.stableLightId))throw std::runtime_error("Controlled light binding changed");
                const VansPunctualShadowLightInput* found=nullptr;
                const auto nativeKind=light.kind==LightKind::Point?VansPunctualShadowLightType::Point:VansPunctualShadowLightType::Spot;
                for(const auto& value:frame.Scene().punctualShadow.lights)
                    if(value.stableLightId==id && value.type==nativeKind)
                    {if(found)throw std::runtime_error("Accepted light identity is ambiguous");found=&value;}
                if(!found || result.lightCount>=result.lights.size())throw std::runtime_error("Accepted light identity unavailable");
                const auto index=found->gpuLightIndex;float intensity=0;
                if(light.kind==LightKind::Point)
                {if(index>=frame.Scene().light.pointLights.size())throw std::runtime_error("Accepted Point index invalid");intensity=frame.Scene().light.pointLights[index].m_Intensity;}
                else
                {if(index>=frame.Scene().light.spotLights.size())throw std::runtime_error("Accepted Spot index invalid");intensity=frame.Scene().light.spotLights[index].m_Intensity;}
                if(!std::isfinite(intensity)||intensity<0.f || intensity!=found->intensity)
                    throw std::runtime_error("Accepted light sources disagree");
                result.lights[result.lightCount++]={light.kind,id,index,intensity};
            }
        }
        catch(const std::exception&){result.available=false;}
        return result;
    }
    void Accepted(uint64_t packet,const Input& input,bool detailedProfiler,VansRenderSystem& renderSystem)
    {
        if(!m_Started || Finished())return;
        try
        {
            // Frame ID zero is the first valid RenderSystem packet. The accepted
            // count supplies availability; subsequent packet IDs must increase.
            if((m_Accepted!=0u && packet<=m_LastPacket) || !input.sceneEpoch)throw std::runtime_error("Accepted packet/scene identity is invalid or regressed");
            if(input.giMode!=m_ExpectedGIMode)throw std::runtime_error("Accepted immutable input has the wrong GI mode");
            if(!m_Epoch)m_Epoch=input.sceneEpoch;
            if(input.sceneEpoch!=m_Epoch)
            {m_ScopeValid=false;throw std::runtime_error("Accepted scene epoch changed; replacement scene will not be edited");}
            ++m_Accepted;m_LastPacket=packet;m_DetailedFrames+=detailedProfiler?1u:0u;
            if(!input.available || input.lightCount!=m_Lights.size())throw std::runtime_error("Accepted controlled light identity unavailable");
            if(!m_Bound)BindOriginals(input,packet);
            Json lightInputs=Json::array();size_t ordinal=0;
            for(const auto& item:m_Lights)
            {
                const auto& light=item.second;const auto& value=input.lights[ordinal++];
                if(value.kind!=light.kind || value.stableLightId!=light.stableLightId || value.intensity!=light.expected)
                    throw std::runtime_error("Accepted light input differs from the controlled runtime value");
                lightInputs.push_back({{"entityGuid",light.guid},{"kind",KindName(light.kind)},
                    {"stableLightId",value.stableLightId},{"index",value.index},{"intensity",value.intensity}});
            }
            for(auto& event:m_Events)
                if(event.applied && event.after<m_Accepted && !event.firstInputPacket)event.firstInputPacket=packet;
            Write({{"kind","acceptedInput"},{"acceptedPacketId",packet},{"acceptedSceneEpoch",input.sceneEpoch},
                {"acceptedCount",m_Accepted},{"acceptedGIMode",VansGIModeName(input.giMode)},{"lightInputs",std::move(lightInputs)}});
            Observe();
            // 捕获事务排在 accepted 边界之后、同计数灯光编辑之前；实际源帧以捕获元数据为准。
            for(const auto& capture:m_Captures)if(capture.after==m_Accepted)CaptureArtifacts(capture,renderSystem);
            for(auto& event:m_Events)if(event.after==m_Accepted)Apply(event);
            if(m_Accepted>=m_End)
            {
                if(!m_ProbeSamples || !m_ConsumerSamples || m_IdentityRegressions || m_DetailedFrames)
                    throw std::runtime_error("GI event observation requires retired producer/consumer samples, monotonic identities and detailed profiling closed");
                for(const auto& item:m_Lights)if(item.second.modified)throw std::runtime_error("Plan ended with an unrestored light");
                for(const auto& event:m_Events)
                    if(!event.applied || !event.firstInputPacket || !event.firstPostProbeAvailable || !event.firstPostConsumerAvailable)
                        throw std::runtime_error("Each event requires a subsequent accepted input and later distinct retired producer/consumer observations");
                m_Complete=true;
            }
        }
        catch(const std::exception& error){Fail(error.what());}
    }
    void Cancel(const std::string& reason,bool originalScope)
    {
        m_ScopeValid=originalScope;Fail(reason);
    }
    void Finalize(const Json& metadata,const std::string& reason)
    {
        if(m_Written)return;
        if(!m_Complete && !m_Failed){m_Failed=true;m_Error="Editor exited before the event plan completed: "+reason;}
        Restore();Observe();m_Rows.flush();
        Json events=Json::array(),lights=Json::array();
        for(const auto& event:m_Events)events.push_back({{"afterAcceptedFrames",event.after},{"entityGuid",event.guid},
            {"kind",KindName(event.kind)},{"stableLightId",m_Lights.at(event.guid).stableLightId},
            {"restore",event.restore},{"applied",event.applied},{"resolvedIntensity",event.applied?Json(event.intensity):Json(nullptr)},{"firstAcceptedInputPacketId",event.firstInputPacket},
            {"latestRetiredProbeObservedAtApply",event.applyObservedProbe},{"latestRetiredConsumerObservedAtApply",event.applyObservedConsumer},
            {"latestRetiredProbeObservedAtApplyAvailable",event.applyObservedProbeAvailable},
            {"latestRetiredConsumerObservedAtApplyAvailable",event.applyObservedConsumerAvailable},
            {"firstRetiredProbeObservedAfterApply",event.firstPostProbe},{"firstRetiredConsumerObservedAfterApply",event.firstPostConsumer},
            {"firstRetiredProbeObservedAfterApplyAvailable",event.firstPostProbeAvailable},
            {"firstRetiredConsumerObservedAfterApplyAvailable",event.firstPostConsumerAvailable}});
        bool restored=true;for(const auto& item:m_Lights)
        {const auto& light=item.second;restored=restored&&!light.modified;
            lights.push_back({{"entityGuid",light.guid},{"kind",KindName(light.kind)},{"stableLightId",light.stableLightId},{"runtimeOriginalIntensity",light.original},
                {"originalSamplePacketId",light.originalPacket},{"restoredInMainRuntime",!light.modified}});}
        const auto diagnosticMetrics=m_DiagnosticMetrics.Report();
        const Json report{{"complete",m_Complete},{"executionPassed",m_Complete&&!m_Failed&&restored},
            {"scope","Native event execution/observability only; no GI quality or FPS acceptance"},
            {"scenePath",m_ScenePath},{"runtimeScope",m_Scope},{"planSource",m_Source},{"planFnv1a64",m_Fingerprint},{"requiresPlay",m_Play},{"expectedGIMode",VansGIModeName(m_ExpectedGIMode)},
            {"acceptedCount",m_Accepted},{"endAfterAcceptedFrames",m_End},{"lastAcceptedPacketId",m_LastPacket},
            {"acceptedSceneEpoch",m_Epoch},{"retiredProbeSamples",m_ProbeSamples},{"retiredConsumerSamples",m_ConsumerSamples},
            {"retiredProbeGaps",m_ProbeGaps},{"retiredConsumerGaps",m_ConsumerGaps},{"identityRegressions",m_IdentityRegressions},
            {"detailedProfilerFrames",m_DetailedFrames},{"diagnosticCaptures",m_CaptureCount},
            {"runtimeRestored",restored},{"error",m_Error},{"events",std::move(events)},{"lights",std::move(lights)},
            {"identityLimits","Accepted packet IDs, backend retired render serials and capture source identities are separate. No equality/causal mapping is inferred. Retired observations after Apply do not identify its first affected GPU frame."},
            {"captureLimits","Explicit captures drain GPU work and pause Main. They are logged and excluded from any FPS/continuous wall-response claim."},
            {"localLightDiff",diagnosticMetrics.at("localLightDiff")},{"metadata",metadata}};
        std::ofstream file(m_Output/"gi_event_report.json",std::ios::binary);file<<report.dump(2)<<'\n';file.flush();
        if(!file)throw std::runtime_error("GI event report could not be saved");
        m_Written=true;
    }
private:
    using Clock=std::chrono::steady_clock;
    VansEditorAutomationGIEvents(API& api,const std::string& source,const std::string& output):m_API(api)
    {
        const auto path=std::filesystem::absolute(std::filesystem::u8path(source));m_Source=path.u8string();
        Vans::VansScopedIOContext context(Vans::VansIODomain::SessionDiagnostics, "Editor.LoadGIEventPlan");
        std::string bytes;
        std::string error;
        if (!Vans::VansFileStorage::ReadAllBytes(path, bytes, error, 65536u))
            throw std::runtime_error("GI event plan cannot be read within the 64 KiB limit. " + error);
        const auto plan = Json::parse(bytes);
        m_Fingerprint=Vans::ComputeMemoryFnv1a64(bytes.data(),bytes.size());
        Keys(plan,{"mode","giMode","endAfterAcceptedFrames","events","captures","captureGeometryParticipation"});
        m_CaptureGeometry=plan.value("captureGeometryParticipation",false);
        if(!VansParseGIMode(plan.at("giMode").get<std::string>(),m_ExpectedGIMode))throw std::runtime_error("Unknown event GI mode");
        const auto mode=plan.at("mode").get<std::string>();if(mode!="preview" && mode!="play")throw std::runtime_error("GI event mode must be preview/play");m_Play=mode=="play";
        m_End=Count(plan.at("endAfterAcceptedFrames"));if(m_End<2u || m_End>20000u)throw std::runtime_error("GI event duration is out of bounds");
        if(!plan.at("events").is_array())throw std::runtime_error("GI events must be an array");
        if(plan.contains("captures")&&!plan.at("captures").is_array())throw std::runtime_error("GI captures must be an array");
        std::map<std::string,bool> changed;
        for(const auto& entry:plan.at("events"))
        {
            Keys(entry,{"afterAcceptedFrames","entityGuid","kind","intensity","restore","expectedOriginalIntensity"});Event event;
            event.after=Count(entry.at("afterAcceptedFrames"));event.guid=entry.at("entityGuid").get<std::string>();
            const auto kind=entry.at("kind").get<std::string>();
            if(kind=="point")event.kind=LightKind::Point;else if(kind=="spot")event.kind=LightKind::Spot;
            else throw std::runtime_error("GI event kind must be point/spot");
            if(!Guid(event.guid) || !event.after || event.after>=m_End || (!m_Events.empty() && event.after<=m_Events.back().after))
                throw std::runtime_error("GI events require GUIDs and strictly increasing accepted counts within the plan");
            event.restore=entry.value("restore",false);
            if(event.restore==entry.contains("intensity"))throw std::runtime_error("Choose exactly one intensity edit or restore");
            if(event.restore && !changed[event.guid])throw std::runtime_error("GI event restore has no preceding edit");
            if(!event.restore){event.intensity=entry.at("intensity").get<float>();if(!std::isfinite(event.intensity)||event.intensity<0.f||event.intensity>1e9f)throw std::runtime_error("Invalid event intensity");}
            auto found=m_Lights.find(event.guid);
            if(found==m_Lights.end())
            {Light light;light.guid=event.guid;light.kind=event.kind;found=m_Lights.emplace(event.guid,std::move(light)).first;}
            else if(found->second.kind!=event.kind)throw std::runtime_error("One event GUID cannot change light kind");
            if(entry.contains("expectedOriginalIntensity"))
            {
                const float expected=entry.at("expectedOriginalIntensity").get<float>();
                if(!std::isfinite(expected)||expected<0.f||expected>1e9f ||
                    (found->second.requireOriginal && found->second.requiredOriginal!=expected))
                    throw std::runtime_error("Invalid/conflicting original light intensity");
                found->second.requireOriginal=true;found->second.requiredOriginal=expected;
            }
            changed[event.guid]=!event.restore;m_Events.push_back(event);
            if(m_Events.size()>16 || m_Lights.size()>4)throw std::runtime_error("GI event count/light count exceeds limit");
        }
        for(const auto& entry:changed)if(entry.second)throw std::runtime_error("Every event light requires an explicit final restore");
        for(const auto& entry:plan.value("captures",Json::array()))
        {
            Keys(entry,{"afterAcceptedFrames","display","giViews"});Capture capture;
            capture.after=Count(entry.at("afterAcceptedFrames"));capture.display=entry.value("display",false);capture.views=entry.value("giViews",false);
            if(!capture.after||capture.after>m_End||(!capture.display&&!capture.views)||(!m_Captures.empty()&&capture.after<=m_Captures.back().after))throw std::runtime_error("Invalid GI event capture schedule");
            m_Captures.push_back(capture);if(m_Captures.size()>8)throw std::runtime_error("GI event capture count exceeds8");
        }
        m_Output=std::filesystem::u8path(output);if(!m_Output.is_absolute())throw std::runtime_error("GI event output must be absolute");
        std::filesystem::create_directories(m_Output);
        if(std::filesystem::exists(m_Output/"gi_event_report.json")||std::filesystem::exists(m_Output/"gi_event_observations.jsonl"))throw std::runtime_error("GI event output already exists");
        m_Rows.open(m_Output/"gi_event_observations.jsonl",std::ios::binary);if(!m_Rows)throw std::runtime_error("GI event observations cannot be opened");
    }
    static uint64_t Count(const Json& value)
    {if(!value.is_number_unsigned())throw std::runtime_error("GI event frame count must be unsigned");return value.get<uint64_t>();}
    static void Keys(const Json& value,std::initializer_list<const char*> allowed)
    {if(!value.is_object())throw std::runtime_error("GI event object expected");for(auto i=value.begin();i!=value.end();++i)if(std::none_of(allowed.begin(),allowed.end(),[&](const char* key){return i.key()==key;}))throw std::runtime_error("Unknown GI event field: "+i.key());}
    static bool Guid(const std::string& value)
    {
        if(value.size()!=36)return false;bool nonzero=false;
        for(size_t i=0;i<value.size();++i){if(i==8||i==13||i==18||i==23){if(value[i]!='-')return false;continue;}
            const char c=value[i];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;nonzero=nonzero||c!='0';}return nonzero;
    }
    static const char* KindName(LightKind kind) {return kind==LightKind::Point?"point":"spot";}
    float Live(const Light& light) const
    {
        uint32_t id=0,index=UINT32_MAX;
        if(!m_API.TryGetRuntimePunctualLightBinding(light.guid,light.kind,id,index) || id!=light.stableLightId)
            throw std::runtime_error("Controlled runtime light identity changed/disappeared");
        const auto snapshot=m_API.GetLightingSettings();float value=0;
        if(light.kind==LightKind::Point)
        {if(index>=snapshot.pointLights.size())throw std::runtime_error("Runtime Point index invalid");value=snapshot.pointLights[index].intensity;}
        else
        {if(index>=snapshot.spotLights.size())throw std::runtime_error("Runtime Spot index invalid");value=snapshot.spotLights[index].intensity;}
        if(!std::isfinite(value)||value<0.f)throw std::runtime_error("Runtime light intensity is invalid");return value;
    }
    void BindOriginals(const Input& input,uint64_t packet)
    {
        size_t ordinal=0;
        for(auto& item:m_Lights)
        {
            auto& light=item.second;const auto& value=input.lights[ordinal++];
            if(value.kind!=light.kind || !value.stableLightId)throw std::runtime_error("Initial light kind/identity invalid");
            light.stableLightId=value.stableLightId;
            light.original=Live(light);light.expected=light.original;light.originalPacket=packet;
            if(value.intensity!=light.original || (light.requireOriginal && light.original!=light.requiredOriginal))
                throw std::runtime_error("Initial accepted light input differs from actual/required runtime intensity");
        }
        m_Bound=true;
    }
    void Set(Light& light,float intensity)
    {
        Vans::EditorAPI::RuntimeEntityPreviewChange change;Vans::EditorAPI::RuntimeLightEdit edit;
        edit.type=light.kind==LightKind::Point?Vans::EditorAPI::RuntimePreviewLightType::Point:Vans::EditorAPI::RuntimePreviewLightType::Spot;edit.entityGuid=light.guid;edit.writeIntensity=true;edit.intensity=intensity;change.lights.push_back(edit);
        const auto recognizeOwnedValue=[&]()
        {if(Live(light)!=intensity)return false;light.expected=intensity;light.modified=intensity!=light.original;return true;};
        bool applied=false;
        try {applied=m_API.ApplyRuntimeEntityPreviewChange(change);}
        catch(...) {try{recognizeOwnedValue();}catch(...){}throw;}
        // API 失败或抛出时也可能已改变 live 值；先登记精确观察到的本次写入，
        // 再进行错误恢复，不覆盖第三方值。
        if(!recognizeOwnedValue() || !applied)throw std::runtime_error("Runtime light intensity edit failed or did not round-trip");
    }
    void Apply(Event& event)
    {
        auto& light=m_Lights.at(event.guid);if(Live(light)!=light.expected)throw std::runtime_error("Event light changed outside the plan");
        const float value=event.restore?light.original:event.intensity;
        if(!event.restore && value==light.expected)throw std::runtime_error("Intensity event does not change its source");
        Set(light,value);event.applied=true;event.intensity=value;
        event.applyObservedProbe=m_LastProbe;event.applyObservedConsumer=m_LastConsumer;
        event.applyObservedProbeAvailable=m_ProbeSamples!=0u;event.applyObservedConsumerAvailable=m_ConsumerSamples!=0u;
        Write({{"kind","lightEdit"},{"acceptedCount",m_Accepted},{"appliedAfterAcceptedPacketId",m_LastPacket},
            {"entityGuid",light.guid},{"lightKind",KindName(light.kind)},{"stableLightId",light.stableLightId},{"intensity",value},{"restore",event.restore},
            {"firstAffectedRetiredProducerSerial",nullptr},{"identityMapping","not inferred"}});m_Rows.flush();
    }
    void Restore()
    {
        for(auto& item:m_Lights)if(item.second.modified)
        {
            try{if(!m_ScopeValid)throw std::runtime_error("Original scene scope is no longer provable; replacement scene not edited");
                if(Live(item.second)!=item.second.expected)throw std::runtime_error("External light edit prevents owned restoration");Set(item.second,item.second.original);}
            catch(const std::exception& error){m_Failed=true;m_Error+=std::string("; restore: ")+error.what();VANS_LOG_ERROR("[GIEvents] "<<error.what());}
        }
    }
    void Fail(const std::string& error)
    {m_Failed=true;m_Error=error;VANS_LOG_ERROR("[GIEvents] "<<error);Restore();}
    void Observe()
    {
        const auto work=m_API.GetGIFrameWork();const auto p=work.probes.renderFrameNumber,c=work.consumers.renderFrameNumber;
        const bool np=work.probes.available && (!m_ProbeSamples || p!=m_LastProbe),nc=work.consumers.available && (!m_ConsumerSamples || c!=m_LastConsumer);
        if(m_Observed && !np && !nc)return;m_Observed=true;
        m_DiagnosticMetrics.Observe(work);
        if(np){if(m_ProbeSamples&&p<m_LastProbe)++m_IdentityRegressions;if(m_ProbeSamples&&p>m_LastProbe)m_ProbeGaps+=p-m_LastProbe-1;m_LastProbe=p;++m_ProbeSamples;}
        if(nc){if(m_ConsumerSamples&&c<m_LastConsumer)++m_IdentityRegressions;if(m_ConsumerSamples&&c>m_LastConsumer)m_ConsumerGaps+=c-m_LastConsumer-1;m_LastConsumer=c;++m_ConsumerSamples;}
        // 只证明 Apply 之后观察到新的退休批次，不证明该批次已消费本次灯光输入。
        for(auto& event:m_Events)if(event.applied)
        {
            if(np && !event.firstPostProbeAvailable && (!event.applyObservedProbeAvailable || p>event.applyObservedProbe))
            {event.firstPostProbe=p;event.firstPostProbeAvailable=true;}
            if(nc && !event.firstPostConsumerAvailable && (!event.applyObservedConsumerAvailable || c>event.applyObservedConsumer))
            {event.firstPostConsumer=c;event.firstPostConsumerAvailable=true;}
        }
        const auto& q=work.probes.queueInput;
        Json queueInput{{"available",q.available},{"gpuManagedResidency",q.gpuManagedResidency},
            {"renderFrameSerial",q.renderFrameSerial},{"frameSlot",q.frameSlot},{"queueInputSerial32",q.queueInputSerial32},
            {"retainedGlobalLightingStamp",q.retainedGlobalLightingStamp},
            {"retainedGlobalLightingSourceAvailable",q.retainedGlobalLightingSourceAvailable},
            {"retainedGlobalLightingSourceMask",q.retainedGlobalLightingSourceMask},{"cpuEventSourceMask",q.cpuEventSourceMask},
            {"geometryResetMask",q.geometryResetMask},{"inputEventCount",q.inputEventCount},
            {"maxProbeUpdates",q.maxProbeUpdates},{"maxLightingDirections",q.maxLightingDirections},
            {"scratchRayCapacity",q.scratchRayCapacity},{"activeCandidates",q.activeCandidates},{"regionCount",q.regionCount},
            {"visibleDemandPush",{{"available",q.available&&q.visibleDemandRecorded},{"recorded",q.visibleDemandRecorded},
                {"receiverView",{q.visibleDemandPush.x,q.visibleDemandPush.y,q.visibleDemandPush.z,q.visibleDemandPush.w}},
                {"scope","Actual 16-byte GIWorldProbeDemand receiverView copied at DispatchCompute call; CPU recording is not proof of execution"}}},
            {"source","CPUInput frozen with retiredGpuStats"},
            {"serialDomain","GIProbeQueueInputSerial32"},
            {"eventScope","cpuEventSourceMask records CPU actions since previous successful command recording; it is not proof of GPU effect"},
            {"retainedStampScope","retainedGlobalLightingStamp and its source mask describe the last write, not an event on every input"},
            {"refreshSource","Actual packed GIProbeQueueRegion.shape.w; queue-serial interval, not wall time"},
            {"scope","Actual recorded queue input paired with this retired probe batch; CPU notification tags do not prove GPU affected work"},
            {"regions",Json::array()}};
        for(uint32_t i=0;q.available && i<q.regionCount && i<q.regions.size();++i)
        {const auto& r=q.regions[i];queueInput["regions"].push_back({{"physicalSlotBasisAvailable",q.gpuManagedResidency},{"physicalSlotCount",r.physicalSlotCount},
            {"activeCandidateCount",r.activeCandidateCount},{"geometryRefreshInterval",r.geometryRefreshInterval}});}
        Json regions=Json::array();for(uint32_t i=0;i<work.probes.regionCount;++i)
        {const auto& r=work.probes.regions[i];regions.push_back({{"fixedWorld",r.fixedWorld},{"attempted",r.probeUpdates},{"completed",r.completedProbes},{"lightingDirections",r.lightingDirections},
            {"resident",r.residentProbes},{"eligible",r.eligibleProbes},{"publishedEligible",r.publishedEligible},{"maximumEligibleAge",r.maximumEligibleAge},
            {"missingResidency",r.missingResidency},{"newResidency",r.newResidency},{"requestedProbes",r.requestedProbes},
            {"geometryRays",r.primaryRays},{"reusedGeometry",r.reusedGeometry},
            {"coldCandidateDemandCount",r.schedulingDemand.x},{"upgradeCandidateDemandCount",r.schedulingDemand.y},
            {"relightCandidateDemandCount",r.schedulingDemand.z},{"maximumCompletedDemandLatency",r.schedulingDemand.w},
            {"residencyPressure",{r.residencyPressure.x,r.residencyPressure.y,r.residencyPressure.z,r.residencyPressure.w}},
            {"supportEnvelopeViolations",r.support.y},{"unrequestedPublications",r.support.z}});}
        const auto& s=work.consumers.ssgi;
        Write({{"kind","retiredObservation"},{"acceptedCountAtObservation",m_Accepted},{"latestAcceptedPacketId",m_LastPacket},
            {"retiredProbeAvailable",work.probes.available},{"retiredProbeRenderSerial",p},{"newProbe",np},
            {"retiredConsumerAvailable",work.consumers.available},{"retiredConsumerRenderSerial",c},{"newConsumer",nc},
            {"geometryResetMask",work.probes.geometryResetMask},{"surfaceContentChange",work.probes.surfaceContentChange},
            {"queueCPUInput",std::move(queueInput)},{"schedulingDemandScope","Visible includes current requested transport support, not only the strict camera frustum; cold/upgrade are visible Classify candidates; relight is visible for fixed-world and all pending for non-fixed-world; counted before due/retry; completed latency is Retire maximum for completed visible nonzero firstDemand in GI queue serials, not milliseconds or continuous eligible wait"},
            {"regions",std::move(regions)},{"directions",s.directionCount},{"screenHits",s.screenHits},{"worldFallbacks",s.worldFallbacks},
            {"unknownDirections",s.unknownDirections},{"validPixels",s.validPixels},{"irradianceFallbackPixels",s.irradianceFallbackPixels},
            {"validAnchors",s.validAnchors},{"surfaceHistoryRejects",s.surfaceHistoryRejects},{"sourceHistoryRejects",s.sourceHistoryRejects}});
    }
    void CaptureArtifacts(const Capture& capture,VansRenderSystem& system)
    {
        const auto directory=m_Output/("gi-event-"+std::to_string(m_Accepted));std::filesystem::create_directories(directory);
        Json result{{"kind","diagnosticCapture"},{"requestedAfterAcceptedPacketId",m_LastPacket},{"acceptedCount",m_Accepted},
            {"diagnosticGpuDrain",true},{"sourcePacketEqualityProven",false}};std::string error;
        ++m_CaptureCount;Write({{"kind","diagnosticCaptureBegin"},{"acceptedCount",m_Accepted},{"requestedAfterAcceptedPacketId",m_LastPacket}});m_Rows.flush();
        if(capture.views)
        {
            if(!system.ExecuteRenderThreadTransaction(std::make_unique<ViewsRead>((directory/"gi_views").u8string(),error)))throw std::runtime_error("GI event views capture failed: "+error);
            Vans::VansScopedIOContext context(Vans::VansIODomain::SessionDiagnostics, "Editor.ReadGIViewCapture");
            std::string bytes;
            if (!Vans::VansFileStorage::ReadAllBytes(directory / "gi_views/capture.json", bytes, error))
                throw std::runtime_error("GI event views metadata cannot be read. " + error);
            const auto data = Json::parse(bytes);
            result["giViews"]={{"path",(directory/"gi_views/capture.json").u8string()},{"backendRenderSerial",data.at("renderFrame")},
                {"retiredConsumerSource",data.at("splitReconstruction").at("source")},{"retiredProbeRenderSerial",data.at("probeSupport").at("renderFrame")}};
        }
        if(capture.display)
        {if(!VansRenderProfileCapture::SaveDisplay(system,(directory/"display.png").u8string(),error))throw std::runtime_error("GI event display capture failed: "+error);
            result["display"]={{"path",(directory/"display.png").u8string()},{"sourceRenderSerialAvailable",false}};}
        Write(std::move(result));m_Rows.flush();Observe();
    }
    void Write(Json row)
    {row["mainObservedSeconds"]=m_Started?std::chrono::duration<double>(Clock::now()-m_Start).count():0.;
        m_Rows<<row.dump()<<'\n';if(!m_Rows)throw std::runtime_error("GI event observation write failed");}
    API& m_API;VansGIMode m_ExpectedGIMode=VansGIMode::ClipmapDDGI;std::filesystem::path m_Output;std::string m_Source,m_Scope,m_ScenePath,m_Error;uint64_t m_Fingerprint=0,m_End=0,m_Epoch=0;
    VansEditorAutomationGIMetrics m_DiagnosticMetrics;
    std::vector<Event> m_Events;std::vector<Capture> m_Captures;std::map<std::string,Light> m_Lights;
    std::ofstream m_Rows;Clock::time_point m_Start{};bool m_Bound=false,m_Play=false,m_Started=false,m_ScopeValid=false,m_Failed=false,m_Complete=false,m_Written=false,m_Observed=false,m_CaptureGeometry=false;
    uint64_t m_Accepted=0,m_LastPacket=0,m_LastProbe=0,m_LastConsumer=0,m_ProbeSamples=0,m_ConsumerSamples=0,m_ProbeGaps=0,m_ConsumerGaps=0,m_DetailedFrames=0,m_CaptureCount=0,m_IdentityRegressions=0;
};
}
