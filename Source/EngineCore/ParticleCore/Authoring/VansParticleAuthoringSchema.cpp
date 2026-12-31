#include "VansParticleGraphProgram.h"
#include "VansParticleAuthoringSchema.h"
#include "../Serialization/VansParticleAssetJsonCodec.h"
#include "../Serialization/VansParticleEmitterJsonCodec.h"
#include "../../AssetCore/Serialization/VansSerializedPathPattern.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <unordered_map>
#include <string_view>
#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace VansGraphics
{
const std::vector<VansParticleFieldRule>& VansParticleAuthoringSchema::Fields()
{
    static const auto fields = []
    {
        std::vector<VansParticleFieldRule> result;
        const auto choice = [&](std::string path, std::vector<std::string> values)
        { result.push_back({std::move(path), std::move(values)}); };
        const auto range = [&](std::string path, double minimum, double maximum, double step = 0.01)
        {
            // 同时容纳作者输入的十进制端点和运行时 float 编码后的端点。
            minimum = std::min(minimum, double(float(minimum)));
            maximum = std::max(maximum, double(float(maximum)));
            result.push_back({std::move(path), {}, true, minimum, maximum, step});
        };
        choice("/global/emissionFrame", {"Source", "World"});
        range("/global/duration", 0.01, 3600);
        range("/global/startDelay", 0, 3600);
        range("/global/fixedStep", 0, 1.0 / 30, 0.0001);
        range("/global/maxSubsteps", 1, 16, 1);
        range("/global/drainFade", 0, 60);
        const std::string emitter = "/emitters/*/", renderer = emitter + "outputs/*/";
        choice(emitter + "backend", {"Auto", "CPU", "GPU"});
        range(emitter + "maxParticles", 1, 65536, 1);
        range(emitter + "emissionChannel", 0, 255, 1);
        choice(emitter + "spawn/type", {"RateOverTime", "Burst", "Event"});
        range(emitter + "spawn/eventCount", 1, 65536, 1);
        range(emitter + "spawn/rate", 0, 65536, 0.1);
        range(emitter + "spawn/bursts/*/time", 0, 3600);
        range(emitter + "spawn/bursts/*/count", 1, 65536, 1);
        range(emitter + "spawn/bursts/*/cycles", 0, 100000, 1);
        range(emitter + "spawn/bursts/*/interval", 0, 3600);
        choice(renderer + "type", {"Billboard", "StretchedBillboard", "Beam", "Mesh", "Ribbon", "Trail", "Volume", "Light", "Decal", "Distortion"});
        range(renderer+"light/radius",.01,1000);
        range(renderer+"light/intensity",0,100000);
        range(renderer+"light/limit",1,16,1);
        choice(renderer+"decal/plane",{"XY","XZ","YZ"});
        range(renderer+"decal/depth",.001,1);
        range(renderer+"distortion/pixels",0,128);
        range(renderer+"stretch/lengthScale",0.01,1000);
        range(renderer+"stretch/velocityScale",0,60);
        for (const char* reference : {"textureGuid", "sixWayLighting/positiveAxesTextureGuid",
            "sixWayLighting/negativeAxesTextureGuid", "spriteCard/lookupTextureGuid",
            "spriteCard/breakupTextureGuid","projectShader/detailGuid","projectShader/maskGuid"})
        {
            VansParticleFieldRule field;
            field.pathPattern = renderer + reference;
            field.textureReference = true;
            result.push_back(std::move(field));
        }
        choice(renderer + "simulationOrder", {"Stable", "OldestFirst", "NewestFirst"});
        choice(renderer + "renderSortMode", {"None", "ByDistance"});
        choice(renderer + "lightingMode", {"UnlitFlipbook", "SixWayLit", "SpriteCard", "ProjectGLSL", "MeshLit"});
        choice(renderer + "spriteCard/orientation", {"Camera", "Axis", "Surface"});
        choice(renderer + "spriteCard/output", {"Alpha", "Additive", "HalfBlendAdd", "BlendAdd"});
        choice(renderer + "spriteCard/channelMix", {"RGBA", "RGBAlpha", "RedAlpha"});
        choice(renderer + "spriteCard/breakup", {"None", "Standard", "Zoom"});
        range(renderer + "spriteCard/breakupZoomScale", 0, 100);
        range(renderer + "spriteCard/aspectRatio", 0.01, 100);
        range(renderer + "spriteCard/pivotY", -1, 1);
        range(renderer + "spriteCard/softIntersection", 0, 10);
        range(renderer + "spriteCard/desaturation", 0, 1);
        range(renderer + "spriteCard/lookupBlend", 0, 1);
        range(renderer + "spriteCard/overbright", 0, 100);
        range(renderer + "spriteCard/sequences/*/firstFrame", 0, 65535, 1);
        range(renderer + "spriteCard/sequences/*/frameCount", 1, 65536, 1);
        choice(renderer + "spriteCard/alphaClock", {"NormalizedEffect", "EffectSeconds", "EmissionPointSeconds"});
        for (const char* curve : {"sizeOverEffect", "alphaOverEffect", "breakupWeightOverEffect"})
        {
            const auto prefix = renderer + "spriteCard/" + curve + "/";
            for (auto field : VansParticleEmitterJsonCodec::FloatCurveFields(renderer + "spriteCard/" + curve,
                std::string(curve) == "alphaOverEffect" ? 3600 : 1))
                result.push_back(std::move(field));
            for (const char* scalar : {"value","min","max","keys/*/value","minKeys/*/value","maxKeys/*/value"})
                range(prefix + scalar, 0, std::string(curve) == "sizeOverEffect" ? 100 : 1);
        }
        range(renderer+"trail/samples",2,64,1);
        range(renderer+"trail/lifetime",.001,60,.001);
        range(renderer+"trail/minDistance",.0001,100,.001);
        range(renderer+"trail/maxDistance",.0001,100,.001);
        range(renderer+"trail/tailWidth",0,1);
        range(renderer+"trail/tailAlpha",0,1);
        range(renderer+"trail/taperExponent",.1,8);
        range(renderer+"ribbon/uvTileLength",0,1000,.01);
        range(renderer+"ribbon/edgeSoftness",0,1,.01);
        choice(renderer + "ribbon/rootMode", {"None", "FollowSource"});
        choice(renderer + "ribbon/stopAttachment", {"KeepUntilInvisible", "DetachOnStop"});
        range(renderer + "ribbon/rootWidth", 0, 100, 0.001);
        range(renderer + "ribbon/maxSegmentLength", 0.001, 100);
        range(renderer + "ribbon/uvFlowSpeed", -100, 100);
        range(renderer + "ribbon/softIntersection", 0, 10, 0.001);
        range(renderer + "ribbon/tipFadeDistance", 0, 10, 0.001);
        for (const char* dimension : {"columns", "rows"})
            range(renderer + "spriteSheet/" + dimension, 1, 256, 1);
        for (const char* field : {"lightIntensity", "ambientIntensity", "emissiveIntensity"})
            range(renderer + "sixWayLighting/" + field, 0, 100);
        range(renderer + "meshMetallic", 0, 1);
        range(renderer + "meshRoughness", 0, 1);
        range(renderer + "sixWayLighting/absorptionStrength", 0, 1);
        range(renderer + "sixWayLighting/lightmapRemapMin", 0, 1);
        range(renderer + "sixWayLighting/lightmapRemapMax", 0, 1);
        range(renderer + "sixWayLighting/shadowDensity", 0, 100);
        range(renderer + "sixWayLighting/shadowSoftness", 0, 16);
        range(renderer + "sixWayLighting/shadowFadeStartMeters", 0, 100000, 0.1);
        range(renderer + "sixWayLighting/shadowFadeEndMeters", 0, 100000, 0.1);
        range(renderer + "sixWayLighting/receiveShadowStrength", 0, 1);
        range(renderer + "volumetric/radiusScale", 0.01, 32);
        range(renderer + "volumetric/maxDistanceMeters", 0.1, 100000, 0.1);
        for (const char* field : {"densityMultiplier", "extinctionPerMeter", "directLightingScale", "skyLightingScale"})
            range(renderer + "volumetric/" + field, 0, 100);
        range(renderer + "volumetric/anisotropy", -0.9, 0.9);
        range(renderer + "volumetric/edgeSoftness", 0.001, 1);
        range(renderer + "volumetric/noiseScaleMeters", .01, 1000);
        range(renderer + "volumetric/noiseStrength", 0, 1);
        range(renderer + "volumetric/noiseVelocity/*", -100, 100);
        range(renderer + "volumetric/rollSpeed", -20, 20);
        range(renderer + "volumetric/injectionPriority", 0, 255, 1);
        std::vector<std::string> initializeModules;
        std::vector<std::string> updateModules;
        for (const VansParticleModuleSchema& module :
            VansParticleEmitterJsonCodec::ModuleSchemas())
        {
            const bool initialize = module.phase == VansParticleModulePhase::Initialize;
            auto& names = initialize ? initializeModules : updateModules;
            names.push_back(module.name);
            const std::string prefix = emitter +
                (initialize ? "initialize/*" : "update/*");
            for (const VansParticleFieldRule& source : module.fields)
            {
                auto field = source;
                field.pathPattern = prefix + field.pathPattern;
                result.push_back(std::move(field));
            }
        }
        choice(emitter + "initialize/*/module", std::move(initializeModules));
        choice(emitter + "update/*/module", std::move(updateModules));
        return result;
    }();
    return fields;
}

Vans::VansSerializedValue VansParticleAuthoringSchema::NewEffect(const std::string& name)
{
    // 预设与工程资产走同一编码入口。ID 只在本特效内唯一。
    VansParticleAsset asset;
    asset.m_Name = name;
    auto emitter = std::make_unique<VansParticleEmitter>();
    emitter->m_Name = "Spray";
    emitter->m_NodeId = 1;
    emitter->m_SpawnConfig.m_Rate = 48;
    auto lifetime = std::make_unique<VansInitLifetimeModule>();
    lifetime->m_NodeId = 2;
    auto speed = std::make_unique<VansInitVelocityModule>();
    speed->m_NodeId = 3;
    speed->m_Speed = 3;
    auto size = std::make_unique<VansInitSizeModule>();
    size->m_NodeId = 4;
    auto gravity = std::make_unique<VansUpdateGravityModule>();
    gravity->m_NodeId = 5;
    gravity->m_Gravity = {0,-4.f,0};
    emitter->m_InitModules.push_back(std::move(lifetime));
    emitter->m_InitModules.push_back(std::move(speed));
    emitter->m_InitModules.push_back(std::move(size));
    emitter->m_UpdateModules.push_back(std::move(gravity));
    emitter->m_Outputs.front().m_NodeId = 6;
    asset.m_Emitters.push_back(std::move(emitter));
    using Value = Vans::VansSerializedValue;
    auto root = VansParticleAssetJsonCodec::Encode(asset);
    const auto parameter = [](int id,const char* label,float amount)
    {
        return Value::Object({{"id",Value::Int(id)},{"name",Value::String(label)},
            {"type",Value::String("Float")},{"value",Value::Float(amount)}});
    };
    const auto bind = [](int id,int target,const char* path)
    {
        return Value::Object({{"source",Value::Int(id)},{"target",Value::Int(target)},{"path",Value::String(path)}});
    };
    Vans::SetSerializedObjectField(root,"graph",Value::Object({
        {"nextId",Value::Int(9)},
        {"parameters",Value::Array({parameter(7,"Rate",asset.m_Emitters[0]->m_SpawnConfig.m_Rate),
                                    parameter(8,"Speed",3)})},
        {"bindings",Value::Array({bind(7,1,"/spawn/rate"),bind(8,3,"/speed")})},
        {"expressions",Value::Array({})},{"layout",Value::Array({})}}));
    return root;
}

Vans::VansSerializedValue VansParticleAuthoringSchema::Defaults()
{
    VansParticleAsset asset;
    VansParticleEmitter emitter;
    using Value = Vans::VansSerializedValue;
    const auto emitterDefault = VansParticleEmitterJsonCodec::EncodeEmitter(emitter);
    // Templates are ordinary authoring snapshots. No runtime preset lookup or second asset format.
    auto templates=Value::Array({});
    for (const auto* label : {"Spray","Streaks","Comet","Sparks","GPU Swirl"})
    {
        auto effect=NewEffect(label);
        const std::string_view name(label);
        const auto field=[&](const char* path)->Value& {
            auto* value=Vans::FindSerializedPointer(effect,path);
            if (!value) throw std::logic_error(std::string("Missing particle template field ")+path);
            return *value;
        };
        field("/emitters/0/name")=Value::String(label);
        if (name=="Streaks")
        {
            field("/emitters/0/outputs/0/type")=Value::String("StretchedBillboard");
            field("/emitters/0/outputs/0/stretch/velocityScale")=Value::Float(.16f);
        }
        if (name=="Comet")
        {
            auto tail=field("/emitters/0/outputs/0");
            Vans::SetSerializedObjectField(tail,"type",Value::String("Trail"));
            Vans::SetSerializedObjectField(tail,"nodeId",Value::Int(9));
            field("/emitters/0/outputs").arrayItems.push_back(std::move(tail));
            field("/emitters/0/maxParticles")=Value::Int(256);
            field("/graph/nextId")=Value::Int(10);
            field("/graph/parameters/0/value")=Value::Float(8);
        }
        if (name=="Sparks")
        {
            field("/emitters/0/backend")=Value::String("Auto");
            field("/emitters/0/maxParticles")=Value::Int(8192);
            field("/emitters/0/spawn/type")=Value::String("Burst");
            field("/emitters/0/spawn/bursts")=Value::Array({Value::Object({
                {"time",Value::Float(0)},{"count",Value::Int(4096)},{"cycles",Value::Int(1)},{"interval",Value::Float(1)}})});
            field("/emitters/0/initialize/0/lifetime/mode")=Value::String("Constant");
            field("/emitters/0/initialize/0/lifetime/value")=Value::Float(1.8f);
            field("/emitters/0/initialize/2/size/mode")=Value::String("Constant");
            field("/emitters/0/initialize/2/size/value")=Value::Float(.025f);
            field("/graph/parameters/0/name")=Value::String("Size");
            field("/graph/parameters/0/value")=Value::Float(.025f);
            field("/graph/bindings/0/target")=Value::Int(4);
            field("/graph/bindings/0/path")=Value::String("/size/value");
        }
        if (name=="GPU Swirl")
        {
            field("/emitters/0/backend")=Value::String("GPU");
            field("/emitters/0/maxParticles")=Value::Int(2048);
            field("/emitters/0/outputs/0/renderSortMode")=Value::String("ByDistance");
            field("/emitters/0/initialize/0/lifetime/mode")=Value::String("RandomBetween");
            field("/emitters/0/initialize/0/lifetime/min")=Value::Float(.6f);
            field("/emitters/0/initialize/0/lifetime/max")=Value::Float(1.5f);
            field("/emitters/0/initialize/2/size/mode")=Value::String("Constant");
            field("/emitters/0/initialize/2/size/value")=Value::Float(.065f);
            field("/graph/parameters/0/value")=Value::Float(640);
            field("/graph/parameters/1/value")=Value::Float(2.5f);
            field("/emitters/0/update").arrayItems.push_back(Value::Object({
                {"module",Value::String("GpuExpression")},{"nodeId",Value::Int(9)},
                {"code",Value::String("position.x += cos(seed * 6.283185 + age * param.y) * param.x;\n"
                    "position.z += sin(seed * 6.283185 + age * param.y) * param.x;\n"
                    "color.r = 0.15 + t; color.g = param.z; color.b = 1;\n"
                    "size *= 1 - t; color.a *= (1 - t) * param.w;")},
                {"param",Value::Array({Value::Float(.35f),Value::Float(5),Value::Float(.7f),Value::Float(1)})}}));
            field("/graph/parameters").arrayItems.push_back(Value::Object({
                {"id",Value::Int(10)},{"name",Value::String("Swirl")},{"type",Value::String("Float4")},
                {"value",field("/emitters/0/update/1/param")}}));
            field("/graph/bindings").arrayItems.push_back(Value::Object({
                {"source",Value::Int(10)},{"target",Value::Int(9)},{"path",Value::String("/param")}}));
            field("/graph/nextId")=Value::Int(11);
        }
        templates.arrayItems.push_back(std::move(effect));
    }
    emitter.m_Outputs.front().m_Card.sequences.emplace_back();
    auto color = std::make_unique<VansInitColorModule>();
    color->m_AlphaScales.emplace_back();
    emitter.m_InitModules.push_back(std::move(color));
    const auto collectionDefaults = VansParticleEmitterJsonCodec::EncodeEmitter(emitter);
    const BurstConfig burst;
    auto key = Value::Object({{"t",Value::Float(1)},{"value",Value::Float(1)}});
    auto stop = Value::Object({{"t",Value::Float(1)},{"color",Value::Array({
        Value::Float(1),Value::Float(1),Value::Float(1),Value::Float(0)})}});
    const auto element = [](const Value& source, const char* pointer)
    {
        const auto* entry = Vans::FindSerializedPointer(source, pointer);
        if (!entry) throw std::logic_error(std::string("Missing particle constructor field ") + pointer);
        return *entry;
    };
    return Value::Object({
        {"asset",VansParticleAssetJsonCodec::Encode(asset)}, {"emitter",emitterDefault},
        {"templates",std::move(templates)},
        {"graphCatalog",VansParticleGraphProgram::Catalog()}, {"modules",VansParticleEmitterJsonCodec::ModuleDefaults()},
        {"arrayElements",Value::Object({{"curve",key},{"keys",key},{"minKeys",key},{"maxKeys",key},{"stops",stop},
            {"bursts",Value::Object({{"time",Value::Float(burst.time)},{"count",Value::Int(burst.count)},
                {"cycles",Value::Int(burst.cycles)},{"interval",Value::Float(burst.interval)}})},
            {"outputs",element(emitterDefault,"/outputs/0")},
            {"sequences",element(collectionDefaults,"/outputs/0/spriteCard/sequences/0")},
            {"alphaScales",element(collectionDefaults,"/initialize/0/alphaScales/0")}})}
    });
}

void VansParticleAuthoringSchema::ValidateFields(const Vans::VansSerializedValue& root)
{
    using Value = Vans::VansSerializedValue;
    using Kind = Value::Kind;
    if (root.kind != Kind::Object) throw std::invalid_argument("Particle asset must be an object");

    // 用末段字段名缩小候选范围，最终仍按完整路径匹配，保持同名字段和通配符语义。
    static const auto candidates = []
    {
        std::unordered_map<std::string_view,std::vector<const VansParticleFieldRule*>> index;
        for (const auto& rule : Fields())
        {
            const std::string_view pattern = rule.pathPattern;
            index[pattern.substr(pattern.rfind('/') + 1)].push_back(&rule);
        }
        return index;
    }();
    std::string path;
    const auto visit = [&](const auto& self, const Value& value, std::string_view key) -> void
    {
        for (auto name : {key,std::string_view("*")})
        {
            const auto match = candidates.find(name);
            if (match == candidates.end()) continue;
            for (const auto* rule : match->second)
            {
                if (!Vans::MatchSerializedPathPattern(rule->pathPattern, path)) continue;
                // angle 既可表示速度圆锥角，也可表示旋转曲线对象。
                if (rule->hasLimits && value.kind != Kind::Object)
                {
                    if (value.kind != Kind::Float && value.kind != Kind::Int)
                        throw std::invalid_argument(path + " must be numeric");
                    const double numeric = Vans::ReadSerializedNumber(value);
                    if (!std::isfinite(numeric) || numeric < rule->minimum || numeric > rule->maximum)
                        throw std::invalid_argument(path + " is outside supported limits");
                }
                if (!rule->choices.empty() && (value.kind != Kind::String ||
                    std::find(rule->choices.begin(),rule->choices.end(),value.stringValue)==rule->choices.end()))
                    throw std::invalid_argument(path + " contains an unsupported option");
            }
        }
        if (value.kind == Kind::Float && !std::isfinite(value.floatValue))
            throw std::invalid_argument(path + " must be finite");
        const auto prefix = path.size();
        const auto child = [&](const auto& token, const Value& item) {
            path.push_back('/');
            path.append(token);
            self(self,item,token);
            path.resize(prefix);
        };
        if (value.kind == Kind::Object)
            for (const auto& field : value.objectFields) child(field.first, field.second);
        if (value.kind == Kind::Array)
            for (size_t i=0;i<value.arrayItems.size();++i) child(std::to_string(i),value.arrayItems[i]);
    };
    visit(visit,root,{});
}
}
