#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansPipeline.h"
#include "VansShader.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "VansVKDevice.h"
#include "VansMesh.h"
#include "../VansMaterial.h"
#include "../VansShaderManager.h"

#include "../../AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <spirv_cross/spirv_cross.hpp>

#include <iostream>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

VkShaderStageFlagBits VansGraphics::ResolveVulkanShaderStage(std::string_view name)
{
	constexpr std::pair<std::string_view, VkShaderStageFlagBits> stages[] = {
		{"vert", VK_SHADER_STAGE_VERTEX_BIT},
		{"tesc", VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT},
		{"tese", VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT},
		{"geom", VK_SHADER_STAGE_GEOMETRY_BIT},
		{"frag", VK_SHADER_STAGE_FRAGMENT_BIT},
		{"comp", VK_SHADER_STAGE_COMPUTE_BIT},
		{"rgen", VK_SHADER_STAGE_RAYGEN_BIT_KHR},
		{"rmiss", VK_SHADER_STAGE_MISS_BIT_KHR},
		{"rahit", VK_SHADER_STAGE_ANY_HIT_BIT_KHR},
		{"rchit", VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR},
		{"rint", VK_SHADER_STAGE_INTERSECTION_BIT_KHR},
	};
	for (const auto& [stageName, stage] : stages)
		if (stageName == name)
			return stage;
	return static_cast<VkShaderStageFlagBits>(0);
}

namespace
{
using ShaderInterface = std::map<std::array<std::uint32_t, 4>, std::vector<std::uint32_t>>;
enum InterfaceClass : std::uint32_t
{
    AtomicCounter = 0x10000u,
    PushConstant,
    StageInput,
    StageOutput,
};

void AppendInterfaceType(const spirv_cross::Compiler& compiler, spirv_cross::TypeID id,
    std::vector<std::uint32_t>& shape)
{
    const auto& type = compiler.get_type(id);
    shape.insert(shape.end(), {static_cast<std::uint32_t>(type.basetype), type.width, type.vecsize, type.columns,
        compiler.get_decoration(id, spv::DecorationArrayStride), static_cast<std::uint32_t>(type.array.size())});
    for (std::size_t i = 0; i < type.array.size(); ++i)
    {
        if (!type.array_size_literal[i])
            throw std::runtime_error("Specialized interface array size cannot be compared");
        shape.push_back(type.array[i]);
    }
    if (type.basetype == spirv_cross::SPIRType::Image || type.basetype == spirv_cross::SPIRType::SampledImage)
    {
        const auto& image = type.image;
        shape.insert(shape.end(), {static_cast<std::uint32_t>(image.dim), image.depth, image.arrayed, image.ms,
            image.sampled, static_cast<std::uint32_t>(image.format)});
        AppendInterfaceType(compiler, image.type, shape);
    }
    shape.push_back(static_cast<std::uint32_t>(type.member_types.size()));
    for (std::uint32_t i = 0; i < type.member_types.size(); ++i)
    {
        for (const auto decoration : {spv::DecorationOffset, spv::DecorationMatrixStride,
                spv::DecorationRowMajor, spv::DecorationColMajor, spv::DecorationNonWritable, spv::DecorationNonReadable,
                spv::DecorationLocation, spv::DecorationComponent, spv::DecorationIndex, spv::DecorationBuiltIn,
                spv::DecorationFlat, spv::DecorationNoPerspective, spv::DecorationPatch, spv::DecorationCentroid,
                spv::DecorationSample})
        {
            shape.push_back(compiler.has_member_decoration(type.self, i, decoration));
            shape.push_back(compiler.get_member_decoration(type.self, i, decoration));
        }
        AppendInterfaceType(compiler, type.member_types[i], shape);
    }
}

ShaderInterface ReflectMaterialPassInterface(const VansGraphics::ShaderModuleData& module)
{
    const auto& bytes = module.m_ShaderSPIRVCode;
    if (bytes.empty() || bytes.size() % sizeof(std::uint32_t) != 0)
        throw std::runtime_error("Invalid material pass SPIR-V");
    std::vector<std::uint32_t> words(bytes.size() / sizeof(std::uint32_t));
    std::memcpy(words.data(), bytes.data(), bytes.size());
    const spirv_cross::Compiler compiler(std::move(words));
    const auto resources = compiler.get_shader_resources();
    ShaderInterface result;
    const auto add = [&](const auto& entries, std::uint32_t category, bool stageIo = false)
    {
        for (const auto& entry : entries)
        {
            const std::array<std::uint32_t, 4> key{category,
                compiler.get_decoration(entry.id, stageIo ? spv::DecorationLocation : spv::DecorationDescriptorSet),
                compiler.get_decoration(entry.id, stageIo ? spv::DecorationComponent : spv::DecorationBinding),
                compiler.get_decoration(entry.id, spv::DecorationIndex)};
            const auto [value, added] = result.try_emplace(key);
            if (!added)
                throw std::runtime_error("Ambiguous material pass shader interface");
            for (const auto decoration : {spv::DecorationNonWritable, spv::DecorationNonReadable,
                    spv::DecorationFlat, spv::DecorationNoPerspective, spv::DecorationPatch,
                    spv::DecorationCentroid, spv::DecorationSample})
                value->second.push_back(compiler.has_decoration(entry.id, decoration));
            value->second.push_back(compiler.get_decoration(entry.id, spv::DecorationInputAttachmentIndex));
            AppendInterfaceType(compiler, entry.type_id, value->second);
        }
    };
    add(resources.uniform_buffers, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    add(resources.storage_buffers, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    add(resources.sampled_images, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    add(resources.separate_images, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    add(resources.separate_samplers, VK_DESCRIPTOR_TYPE_SAMPLER);
    add(resources.storage_images, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    add(resources.subpass_inputs, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT);
    add(resources.acceleration_structures, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
    add(resources.atomic_counters, AtomicCounter);
    add(resources.push_constant_buffers, PushConstant);
    add(resources.stage_inputs, StageInput, true);
    add(resources.stage_outputs, StageOutput, true);
    return result;
}

bool ValidateMaterialPassInterface(
    const std::map<VkShaderStageFlagBits, VansGraphics::ShaderModuleData>& candidate,
    const std::map<VkShaderStageFlagBits, VansGraphics::ShaderModuleData>& active,
    std::string& error)
{
    if (candidate.size() != active.size())
    {
        error = "Shader stage set differs from the active material pass";
        return false;
    }
    try
    {
        for (const auto& [stage, module] : candidate)
        {
            const auto original = active.find(stage);
            if (original == active.end() ||
                (module.m_ShaderSPIRVCode != original->second.m_ShaderSPIRVCode &&
                    ReflectMaterialPassInterface(module) != ReflectMaterialPassInterface(original->second)))
            {
                error = "Shader interface differs from the active material pass";
                return false;
            }
        }
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
    return true;
}

std::filesystem::path FindShaderRoot(const std::filesystem::path& sourceFolder)
{
	std::filesystem::path current = sourceFolder;
	while (!current.empty() && current != current.root_path())
	{
		std::string name = current.filename().string();
		std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});
		if (name == "shaders")
			return current;
		current = current.parent_path();
	}
	return sourceFolder;
}

std::string BuildStableUnmanagedProgramId(const std::string& shaderFolder)
{
	const std::filesystem::path normalized = std::filesystem::path(shaderFolder).lexically_normal();
	std::filesystem::path relative;
	bool afterShaderRoot = false;
	for (const auto& component : normalized)
	{
		std::string name = component.string();
		std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});
		if (afterShaderRoot)
			relative /= component;
		else if (name == "shaders")
			afterShaderRoot = true;
	}
	return afterShaderRoot && !relative.empty()
		? std::string("Unmanaged/") + relative.generic_u8string()
		: std::string("Unmanaged/") + normalized.filename().generic_u8string();
}

bool CompileShaderModuleData(
	const std::string& shader_folder,
	VansGraphics::ShaderType shaderType,
	const std::map<VkShaderStageFlagBits, std::string>& explicitStageFiles,
	const std::string& programId,
	const std::filesystem::path& artifactRoot,
	std::map<VkShaderStageFlagBits, VansGraphics::ShaderModuleData>& outModuleData,
	Vans::VansShaderArtifactPrepareResult& outPrepared, bool allowFallback)
{
	outModuleData.clear();
	Vans::VansShaderCompileRequest request;
	request.programId = programId.empty() ? shader_folder : programId;
	request.sourceFolder = shader_folder;
	request.artifactRoot = artifactRoot;
	const auto resolveStage = [shaderType](const std::string& name)
	{
		const auto stage = VansGraphics::ResolveVulkanShaderStage(name);
		const bool rayTracingStage = (stage & (VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT)) == 0;
		return rayTracingStage == (shaderType == VansGraphics::ShaderType::RayTracing)
			? stage : static_cast<VkShaderStageFlagBits>(0);
	};
	const bool cookedRuntime = Vans::VansShaderArtifactCache::IsCookedOnlyMode();
	if (!cookedRuntime)
	{
		request.includeRoots.push_back(FindShaderRoot(request.sourceFolder));
		std::vector<std::filesystem::path> files;
		files.reserve(explicitStageFiles.size());
		for (const auto& entry : explicitStageFiles) files.emplace_back(entry.second);
		std::string error;
		if (!Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder, files, request.stages, error))
		{
			VANS_LOG_ERROR("[ShaderArtifact] " << request.programId << ": " << error);
			return false;
		}
		for (const auto& source : request.stages)
		{
			const auto stage = resolveStage(source.stage);
			if (stage == 0 || (!explicitStageFiles.empty() && !explicitStageFiles.count(stage)))
			{
				VANS_LOG_ERROR("[ShaderArtifact] Unexpected source stage '" << source.stage << "' for '" << request.programId << "'");
				return false;
			}
			VansGraphics::ShaderModuleData data;
			data.m_ShaderType = source.stage;
			data.m_ShaderTextResourceFileName = source.sourcePath.string();
			outModuleData.emplace(stage, std::move(data));
		}
	}

	auto& cache = Vans::VansShaderArtifactCache::Get();
	outPrepared = cookedRuntime ? cache.LoadCooked(request) : cache.Prepare(request, allowFallback);
	for (const std::string& diagnostic : outPrepared.compileResult.diagnostics)
	{
		if (outPrepared.success)
			VANS_LOG_WARN("[ShaderArtifact] " << request.programId << ": " << diagnostic);
		else
			VANS_LOG_ERROR("[ShaderArtifact] " << request.programId << ": " << diagnostic);
	}
	if (!outPrepared.success)
		return false;

	for (const auto& compiled : outPrepared.compileResult.stages)
	{
		const auto stage = resolveStage(compiled.stage);
		if (stage == 0 || compiled.spirv.empty())
		{
			VANS_LOG_ERROR("[ShaderArtifact] Artifact stage set does not match program '" << request.programId << "'");
			return false;
		}
		auto module = outModuleData.find(stage);
		if (module == outModuleData.end())
		{
			if (!request.stages.empty())
			{
				VANS_LOG_ERROR("[ShaderArtifact] Artifact contains an unexpected stage for '" << request.programId << "'");
				return false;
			}
			VansGraphics::ShaderModuleData moduleData;
			moduleData.m_ShaderType = compiled.stage;
			module = outModuleData.emplace(stage, std::move(moduleData)).first;
		}
		if (!module->second.m_ShaderSPIRVCode.empty())
		{
			VANS_LOG_ERROR("[ShaderArtifact] Duplicate cooked stage '" << compiled.stage << "' for '" << request.programId << "'");
			return false;
		}
		module->second.m_ShaderSPIRVCode.resize(compiled.spirv.size() * sizeof(std::uint32_t));
		std::memcpy(module->second.m_ShaderSPIRVCode.data(), compiled.spirv.data(), module->second.m_ShaderSPIRVCode.size());
	}
	for (const auto& [stage, moduleData] : outModuleData)
	{
		(void)stage;
		if (moduleData.m_ShaderSPIRVCode.empty())
			return false;
	}
	return true;
}

void DestroyShaderModuleData(VkDevice device, std::map<VkShaderStageFlagBits, VansGraphics::ShaderModuleData>& moduleData)
{
	for (auto& shader_module_data : moduleData)
	{
		if (shader_module_data.second.m_ShaderModule != VK_NULL_HANDLE)
			VansGraphics::vkDestroyShaderModule(device, shader_module_data.second.m_ShaderModule, nullptr);
		shader_module_data.second.m_ShaderModule = VK_NULL_HANDLE;
	}
	moduleData.clear();
}

bool CreateShaderModulesFromData(VkDevice device, std::map<VkShaderStageFlagBits, VansGraphics::ShaderModuleData>& moduleData)
{
	for (auto& shader_module_data : moduleData)
	{
		VkShaderModuleCreateInfo shader_module_create_info =
		{
			VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
			nullptr,
			0,
			shader_module_data.second.m_ShaderSPIRVCode.size(),
			reinterpret_cast<uint32_t const*>(shader_module_data.second.m_ShaderSPIRVCode.data())
		};
		VkResult result = VansGraphics::vkCreateShaderModule(device, &shader_module_create_info, nullptr, &shader_module_data.second.m_ShaderModule);
		if (VK_SUCCESS != result)
		{
			VANS_LOG_ERROR("Could not create a shader module.");
			DestroyShaderModuleData(device, moduleData);
			return false;
		}
	}
	return true;
}
}

bool VansGraphics::VansShader::InitShader(VkDevice& logic_device, const std::string& shader_folder,
	const std::map<VkShaderStageFlagBits, std::string>& stageFiles, Vans::VansShaderArtifactSelection* deferredArtifact)
{
	m_ShaderFolder = shader_folder;
	m_ShaderType = ShaderType::Normal;
	m_ExplicitStageFiles = stageFiles;
	m_PipelineProgramDesc.name = m_PipelineProgramDesc.name.empty()
		? BuildStableUnmanagedProgramId(shader_folder) : m_PipelineProgramDesc.name;
	m_PipelineProgramDesc.shaderPath = shader_folder;
	m_PipelineProgramDesc.kind = VansPipelineProgramKind::Graphics;
	m_PipelineProgramDesc.stages = VansPipelineDescriptorBuilder::BuildStageFiles(
		shader_folder,
		m_PipelineProgramDesc.kind,
		stageFiles);

	m_SupportMRTOutput = false;

	std::map<VkShaderStageFlagBits, ShaderModuleData> moduleData;
	Vans::VansShaderArtifactPrepareResult prepared;
	bool result = CompileShaderModuleData(
		m_ShaderFolder, m_ShaderType, m_ExplicitStageFiles,
		m_PipelineProgramDesc.name, m_ArtifactRoot, moduleData, prepared, deferredArtifact == nullptr);
	if (!result)
	{
		VANS_LOG_ERROR("shader translation failed");
		return false;
	}

	result = CreateShaderModulesFromData(logic_device, moduleData);
	if (!result)
	{
		VANS_LOG_ERROR("create shader module failed");
		return false;
	}

	DestroyShaderModuleData(logic_device, m_ShaderModuleDataMap);
	m_ShaderModuleDataMap = std::move(moduleData);
	m_PipelineProgramDesc.shaderBinaryHash = prepared.binaryHash;
	if (deferredArtifact)
		*deferredArtifact = prepared.Selection();
	else if (!Vans::VansShaderArtifactCache::IsCookedOnlyMode() &&
		!Vans::VansShaderArtifactCache::Get().CommitActive(prepared))
		VANS_LOG_WARN("[ShaderArtifact] Failed to commit active artifact for '" << m_PipelineProgramDesc.name << "'");

	m_LogicDevice = logic_device;

	m_PushConstantSize = 0;

	m_PushConstantData = nullptr;

	return true;
}

bool VansGraphics::VansShader::ReplaceShaderModulesFromSPIRV(
	const std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>>& stageSpirv,
	bool preserveMaterialPassInterface,
	std::string& error)
{
	if (stageSpirv.empty())
	{
		error = "compiled shader candidate has no stages";
		return false;
	}

	std::map<VkShaderStageFlagBits, ShaderModuleData> candidate;
	for (const auto& [stage, words] : stageSpirv)
	{
		if (words.empty() || words.front() != 0x07230203u)
		{
			error = "compiled shader candidate contains invalid SPIR-V";
			return false;
		}

		ShaderModuleData moduleData;
		const auto activeIt = m_ShaderModuleDataMap.find(stage);
		if (activeIt != m_ShaderModuleDataMap.end())
		{
			moduleData.m_ShaderTextResourceFileName = activeIt->second.m_ShaderTextResourceFileName;
			moduleData.m_ShaderType = activeIt->second.m_ShaderType;
		}

		moduleData.m_ShaderSPIRVCode.resize(words.size() * sizeof(std::uint32_t));
		std::memcpy(moduleData.m_ShaderSPIRVCode.data(), words.data(), moduleData.m_ShaderSPIRVCode.size());
		candidate.emplace(stage, std::move(moduleData));
	}

	if (preserveMaterialPassInterface && !ValidateMaterialPassInterface(candidate, m_ShaderModuleDataMap, error))
		return false;

	if (!CreateShaderModulesFromData(m_LogicDevice, candidate))
	{
		error = "failed to create Vulkan shader modules from compiled candidate";
		return false;
	}

	DestroyShaderModuleData(m_LogicDevice, m_ShaderModuleDataMap);
	m_ShaderModuleDataMap = std::move(candidate);

	std::uint64_t binaryHash = 14695981039346656037ull;
	for (const auto& [stage, module] : m_ShaderModuleDataMap)
	{
		const std::uint32_t stageValue = static_cast<std::uint32_t>(stage);
		for (const auto* bytes = reinterpret_cast<const unsigned char*>(&stageValue);
			bytes != reinterpret_cast<const unsigned char*>(&stageValue) + sizeof(stageValue); ++bytes)
		{
			binaryHash ^= *bytes;
			binaryHash *= 1099511628211ull;
		}
		for (unsigned char byte : module.m_ShaderSPIRVCode)
		{
			binaryHash ^= byte;
			binaryHash *= 1099511628211ull;
		}
	}
	m_PipelineProgramDesc.shaderBinaryHash = binaryHash == 0 ? 1 : binaryHash;
	error.clear();
	return true;
}

bool VansGraphics::VansShader::InitRayTracingShader(VkDevice& logic_device, const std::string& shader_folder,
	const std::map<VkShaderStageFlagBits, std::string>& stageFiles, Vans::VansShaderArtifactSelection* deferredArtifact)
{
	std::string shader_folder_string = shader_folder;
	m_ShaderFolder = shader_folder;
	m_ShaderType = ShaderType::RayTracing;
	m_ExplicitStageFiles = stageFiles;
	m_PipelineProgramDesc.name = m_PipelineProgramDesc.name.empty()
		? BuildStableUnmanagedProgramId(shader_folder) : m_PipelineProgramDesc.name;
	m_PipelineProgramDesc.shaderPath = shader_folder;
	m_PipelineProgramDesc.kind = VansPipelineProgramKind::RayTracing;
	m_PipelineProgramDesc.stages = VansPipelineDescriptorBuilder::BuildStageFiles(
		shader_folder,
		m_PipelineProgramDesc.kind,
		stageFiles);
	std::map<VkShaderStageFlagBits, ShaderModuleData> moduleData;
	Vans::VansShaderArtifactPrepareResult prepared;
	bool result = CompileShaderModuleData(
		shader_folder_string, ShaderType::RayTracing, m_ExplicitStageFiles,
		m_PipelineProgramDesc.name, m_ArtifactRoot, moduleData, prepared, deferredArtifact == nullptr);
	if (!result)
	{
		VANS_LOG_ERROR("shader translation failed");
		return false;
	}
	VANS_LOG("before ray tracing create shader module");
	result = CreateShaderModulesFromData(logic_device, moduleData);
	if (!result)
	{
		VANS_LOG_ERROR("create shader module failed");
		return false;
	}
	DestroyShaderModuleData(logic_device, m_ShaderModuleDataMap);
	m_ShaderModuleDataMap = std::move(moduleData);
	m_PipelineProgramDesc.shaderBinaryHash = prepared.binaryHash;
	if (deferredArtifact)
		*deferredArtifact = prepared.Selection();
	else if (!Vans::VansShaderArtifactCache::IsCookedOnlyMode() &&
		!Vans::VansShaderArtifactCache::Get().CommitActive(prepared))
		VANS_LOG_WARN("[ShaderArtifact] Failed to commit active artifact for '" << m_PipelineProgramDesc.name << "'");
	m_LogicDevice = logic_device;

	m_PushConstantSize = 0;

	m_PushConstantData = nullptr;
	return true;
}

void VansGraphics::VansShader::DestroyShaderMoulde()
{
	DestroyShaderModuleData(m_LogicDevice, m_ShaderModuleDataMap);
}

bool VansGraphics::VansGraphicsShader::CanReplaceMaterialPass(const VansGraphicsShader& current, std::string& error) const
{
    const auto& nextState = GetPipelineProgramDesc().graphicsState;
    const auto& currentState = current.GetPipelineProgramDesc().graphicsState;
    if (!ValidateGraphicsAttachmentBlends(nextState, error))
        return false;
    if (GetPushConstantSize() != current.GetPushConstantSize() || nextState.primitiveTopology != currentState.primitiveTopology ||
        nextState.patchControlPoints != currentState.patchControlPoints ||
        nextState.colorAttachmentCount != currentState.colorAttachmentCount ||
        m_ShaderModuleDataMap.size() != current.m_ShaderModuleDataMap.size())
    {
        error = "Shader pipeline contract differs from the active material pass";
        return false;
    }
    return ValidateMaterialPassInterface(m_ShaderModuleDataMap, current.m_ShaderModuleDataMap, error);
}

const VansGraphics::VansMaterialPassBinding& VansGraphics::VansGraphicsShader::PublishMaterialPassBinding()
{
    const bool builtin=m_AssetName=="Shadow";
    const bool eligible=GetPushConstantSize()==0;
    const bool shadowPosition=!GetPipelineProgramDesc().graphicsState.depthClamp &&
        VansShaderManager::Get().MatchesRegisteredVertexProgram(*this,
            {"PunctualShadow","PunctualShadowAlphaTest","HairPunctualShadow","Shadow","ShadowAlphaTest","HairShadow"});
    if(m_MaterialPassBinding)
    {
        if(m_MaterialPassBinding->builtinStaticShadow==builtin && m_MaterialPassBinding->instancedDrawEligible==eligible &&
            m_MaterialPassBinding->builtinShadowPosition==shadowPosition)return *m_MaterialPassBinding;
        m_RetiredMaterialPassBindings.push_back(std::move(m_MaterialPassBinding));
    }
    m_MaterialPassBinding=std::make_unique<const VansMaterialPassBinding>(VansMaterialPassBinding{this,builtin,eligible,shadowPosition});
    return *m_MaterialPassBinding;
}

void VansGraphics::VansGraphicsShader::RefreshMaterialPassBinding()
{
    const auto* before=m_MaterialPassBinding.get();const auto& binding=PublishMaterialPassBinding();
    if(before==&binding)return;
    const auto dependents=m_MaterialDependents;
    for(auto* material:dependents)material->OnShaderBindingPublished(*this,binding);
}

void VansGraphics::VansGraphicsShader::RegisterMaterialDependent(VansMaterial& material)
{
    if(std::find(m_MaterialDependents.begin(),m_MaterialDependents.end(),&material)==m_MaterialDependents.end())
        m_MaterialDependents.push_back(&material);
}

void VansGraphics::VansGraphicsShader::NotifyMaterialContentsChanged()
{
    for(auto* material:m_MaterialDependents)material->NotifyMaterialContentChanged();
}

void VansGraphics::VansGraphicsShader::UnregisterMaterialDependent(VansMaterial& material)
{ m_MaterialDependents.erase(std::remove(m_MaterialDependents.begin(),m_MaterialDependents.end(),&material),m_MaterialDependents.end()); }

VansGraphics::VansGraphicsShader::~VansGraphicsShader()
{
    // 结构事务已退役 GPU/帧读者；先撤销借用关系，再销毁 record 与 native owner。
    while(!m_MaterialDependents.empty())m_MaterialDependents.back()->OnShaderRetiring(*this);
}

const VansGraphics::VansGraphicsDrawBinding& VansGraphics::VansGraphicsShader::PublishDrawBinding(
    VansMesh& mesh,const std::vector<VkDescriptorSetLayout>& layouts)
{
    const auto& pass=PublishMaterialPassBinding();
    if(layouts.empty() || std::any_of(layouts.begin(),layouts.end(),[](auto layout){return layout==VK_NULL_HANDLE;}))
        throw std::invalid_argument("Graphics draw resource requires published descriptor layouts");
    const auto& bindings=mesh.m_VertexInputBindingDescriptions;
    const auto& attributes=mesh.m_VertexInputAttributeDescriptions;
    const auto sameBindings=[](const auto& a,const auto& b)
    { return a.binding==b.binding && a.stride==b.stride && a.inputRate==b.inputRate; };
    const auto sameAttributes=[](const auto& a,const auto& b)
    { return a.location==b.location && a.binding==b.binding && a.format==b.format && a.offset==b.offset; };
    for(const auto& source:m_DrawBindings)
        if(source->passBinding==&pass && source->layouts==layouts && source->vertexBindings.size()==bindings.size() &&
            source->vertexAttributes.size()==attributes.size() &&
            std::equal(bindings.begin(),bindings.end(),source->vertexBindings.begin(),sameBindings) &&
            std::equal(attributes.begin(),attributes.end(),source->vertexAttributes.begin(),sameAttributes))
            return *source;
    auto source=std::unique_ptr<VansGraphicsDrawBinding>(new VansGraphicsDrawBinding());
    source->passBinding=&pass;source->layouts=layouts;
    source->vertexBindings=bindings;source->vertexAttributes=attributes;
    source->bindingIndex=m_DrawBindings.size();
    const auto* result=source.get();m_DrawBindings.push_back(std::move(source));
    return *result;
}

VansGraphics::VansGraphicsShader::DrawBindingContext&
VansGraphics::VansGraphicsShader::PublishDrawBindingContext(const GlobalStateData& state)
{
    for(auto& context:m_DrawBindingContexts)
        if(context->key.owner==state.renderPassOwner && context->key.subpass==state.currentSubpass &&
            context->key.samples==state.rasterizationSamples && context->key.sampleShading==state.sampleShadingEnable)
        {
            if(!context->key.Matches(state))
            {
                context->key.Adopt(state);context->preparedGeneration=0;
                std::fill(context->bindingGenerations.begin(),context->bindingGenerations.end(),0);
                for(auto& binding:context->bindings)if(binding)*binding={};
            }
            return *context;
        }
    auto context=std::make_unique<DrawBindingContext>();
    context->key.Adopt(state);
    auto* result=context.get();m_DrawBindingContexts.push_back(std::move(context));return *result;
}

const VansGraphics::VansPreparedGraphicsDrawBinding& VansGraphics::VansGraphicsShader::PublishNativeDrawBinding(
    const VansGraphicsDrawBinding& binding,const GlobalStateData& state)
{
    auto& context=PublishDrawBindingContext(state);
    context.bindings.resize(m_DrawBindings.size());context.bindingGenerations.resize(m_DrawBindings.size());
    auto& native=context.bindings[binding.bindingIndex];
    if(!native)
    {
        native=std::make_unique<VansPreparedGraphicsDrawBinding>();context.preparedGeneration=0;
    }
    return *native;
}

const VansGraphics::VansPreparedGraphicsDrawBinding& VansGraphics::VansGraphicsShader::PrepareNativeDrawBinding(
    VkDevice& device,const VansGraphicsDrawBinding& source,GlobalStateData state)
{
    const auto& native=PublishNativeDrawBinding(source,state);
    auto& context=PublishDrawBindingContext(state);
    auto& generation=context.bindingGenerations[source.bindingIndex];
    if(generation!=m_DrawPipelineGeneration)
    {
        VANS_PROFILE_SCOPE("GraphicsResources::PreparePipeline",Vans::ProfileCategory::RenderPrepare);
        state.vertexInputBindingDescriptions=&source.vertexBindings;
        state.vertexInputAttributeDescriptions=&source.vertexAttributes;
        auto* pipeline=GetGraphicsPipeline(device,state,source.layouts);
        if(!pipeline)throw std::runtime_error("Canonical graphics pipeline preparation failed");
        auto& output=const_cast<VansPreparedGraphicsDrawBinding&>(native);
        output.pipeline=pipeline->GetNativePipeline();output.pipelineLayout=pipeline->GetNativePipelineLayout();
        output.pipelineHash=pipeline->GetDescriptorKey().hash;generation=m_DrawPipelineGeneration;
    }
    return native;
}

bool VansGraphics::VansGraphicsShader::PrepareDrawBindings(VkDevice& device,GlobalStateData state)
{
    const auto found=std::find_if(m_DrawBindingContexts.begin(),m_DrawBindingContexts.end(),
        [&](const auto& context){return context->key.Matches(state);});
    if(found==m_DrawBindingContexts.end())return false;
    auto& context=**found;
    if(context.preparedGeneration==m_DrawPipelineGeneration)return false;
    // 只准备已被当前 context 借用的 canonical 组合；native 地址稳定，跨 pass 不覆盖。
    for(std::size_t index=0;index<context.bindings.size();++index)
        if(context.bindings[index] && m_DrawBindings[index]->activeNodeReferences!=0)
            PrepareNativeDrawBinding(device,*m_DrawBindings[index],state);
    context.preparedGeneration=m_DrawPipelineGeneration;
    return true;
}

void VansGraphics::VansGraphicsShader::RetainDrawBinding(const VansGraphicsDrawBinding& binding)
{
    if(const_cast<VansGraphicsDrawBinding&>(binding).activeNodeReferences++==0)
        for(auto& context:m_DrawBindingContexts)context->preparedGeneration=0;
}

void VansGraphics::VansGraphicsShader::ReleaseDrawBinding(const VansGraphicsDrawBinding& binding)
{
    --const_cast<VansGraphicsDrawBinding&>(binding).activeNodeReferences;
}

VansGraphics::VansVKGraphicsPipeline* VansGraphics::VansGraphicsShader::GetGraphicsPipeline(VkDevice& logic_device, GlobalStateData& global_state_data,const std::vector<VkDescriptorSetLayout>& descriptorset_layouts)
{
	std::lock_guard<std::mutex> lock(m_GraphicsPipelineMutex);
	m_PipelineProgramDesc.kind = VansPipelineProgramKind::Graphics;
	m_PipelineProgramDesc.pushConstantSize = m_PushConstantSize;
	const uint32_t pushConstantSize = m_PushConstantSize > 0
		? static_cast<uint32_t>(m_PushConstantSize) : 0;
	const auto* vertexBindings = global_state_data.vertexInputBindingDescriptions;
	const auto* vertexAttributes = global_state_data.vertexInputAttributeDescriptions;
	auto matchesRequest = [&](const GraphicsPipelineVariantEntry& entry)
	{
		return VansPipelineDescriptorBuilder::MatchesVariant(
				entry.identity,
				m_PipelineProgramDesc,
				global_state_data.currentRenderPass,
				global_state_data.currentSubpass,
				descriptorset_layouts,
				pushConstantSize,
				vertexBindings,
				vertexAttributes,
				global_state_data.rasterizationSamples,
				global_state_data.sampleShadingEnable);
	};

	if (m_LastGraphicsPipelineVariant != nullptr && matchesRequest(*m_LastGraphicsPipelineVariant))
	{
		m_GraphicsPipeline = m_LastGraphicsPipelineVariant->pipeline;
		return m_GraphicsPipeline.get();
	}

	// 高频连续绘制通常沿用上一变体；完整字段相等已足以证明命中，不必先逐字节重算 hash。
	const uint64_t variantHash = VansPipelineDescriptorBuilder::BuildVariantHash(
		m_PipelineProgramDesc, global_state_data.currentRenderPass, global_state_data.currentSubpass,
		descriptorset_layouts, pushConstantSize, vertexBindings, vertexAttributes,
		global_state_data.rasterizationSamples, global_state_data.sampleShadingEnable);
	const auto variantRange = m_GraphicsPipelineVariants.equal_range(variantHash);
	for (auto it = variantRange.first; it != variantRange.second; ++it)
	{
		if (!matchesRequest(it->second))
			continue;
		m_LastGraphicsPipelineVariant = &it->second;
		m_GraphicsPipeline = it->second.pipeline;
		return m_GraphicsPipeline.get();
	}

	// The expensive canonical descriptor and Vulkan create-info are cold-path
	// work: only build them when this shader/runtime combination is new.
	m_GraphicsPipelineCreateInfo.Clear();
	m_GraphicsPipelineCreateInfo.descriptorset_layouts = descriptorset_layouts;
	m_GraphicsPipelineCreateInfo.push_constant_size = m_PushConstantSize;
	m_GraphicsPipelineCreateInfo.pipeline_program_desc = m_PipelineProgramDesc;

	//创建pipeline
	InitGraphicsPipelinInfo(global_state_data);
	bool result = CreateGraphicsPipeline(logic_device, global_state_data);
	if (!result)
	{
		VANS_LOG_ERROR("create graphics pipeline failed");
		return NULL;
	}

	const uint32_t vertexBindingCount = vertexBindings
		? static_cast<uint32_t>(vertexBindings->size()) : 0;
	const uint32_t vertexAttributeCount = vertexAttributes
		? static_cast<uint32_t>(vertexAttributes->size()) : 0;
	VansPipelineRuntimeDesc runtimeDesc = VansPipelineDescriptorBuilder::BuildRuntimeDesc(
		global_state_data.currentRenderPass,
		global_state_data.currentSubpass,
		descriptorset_layouts,
		pushConstantSize,
		vertexBindingCount,
		vertexAttributeCount,
		global_state_data.rasterizationSamples,
		global_state_data.sampleShadingEnable);
	if (vertexBindings)
		runtimeDesc.vertexBindings = *vertexBindings;
	if (vertexAttributes)
		runtimeDesc.vertexAttributes = *vertexAttributes;

	VansPipelineVariantIdentity identity;
	identity.hash = variantHash;
	identity.shaderBinaryHash = m_PipelineProgramDesc.shaderBinaryHash;
	identity.pushConstantSize = m_PipelineProgramDesc.pushConstantSize;
	identity.graphicsState = m_PipelineProgramDesc.graphicsState;
	identity.runtimeDesc = std::move(runtimeDesc);
	GraphicsPipelineVariantEntry entry{ std::move(identity), m_GraphicsPipeline };
	auto inserted = m_GraphicsPipelineVariants.emplace(variantHash, std::move(entry));
	m_LastGraphicsPipelineVariant = &inserted->second;
	return m_GraphicsPipeline.get();
}

void VansGraphics::VansGraphicsShader::SetDrawStateData(VkBool32 depthTestEnable, VkBool32 depthWriteEnable, VkCompareOp depthCompareOp, VkCullModeFlags cullmode)
{
	m_DrawStateData.depthTestEnable = depthTestEnable;
	m_DrawStateData.depthWriteEnable = depthWriteEnable;
	m_DrawStateData.depthCompareOp = depthCompareOp;
	m_DrawStateData.cullMode = cullmode;
	SyncPipelineGraphicsStateDesc();
}

void VansGraphics::VansGraphicsShader::ApplyGraphicsStateDesc(const VansGraphicsPipelineStateDesc& graphicsState)
{
	m_DrawStateData.depthTestEnable = graphicsState.depthTest;
	m_DrawStateData.depthWriteEnable = graphicsState.depthWrite;
	m_DrawStateData.depthCompareOp = graphicsState.depthCompareOp;
	m_DrawStateData.depthBoundsTestEnable = graphicsState.depthBoundsTest;
	m_DrawStateData.stencilTestEnable = graphicsState.stencilTest;
	m_DrawStateData.front = graphicsState.stencilFront;
	m_DrawStateData.back = graphicsState.stencilBack;
	m_DrawStateData.minDepthBounds = graphicsState.minDepthBounds;
	m_DrawStateData.maxDepthBounds = graphicsState.maxDepthBounds;
	m_DrawStateData.cullMode = graphicsState.cullMode;
	m_DrawStateData.polygonMode = graphicsState.polygonMode;
	m_DrawStateData.frontFace = graphicsState.frontFace;
	m_DrawStateData.primitiveTopology = graphicsState.primitiveTopology;
	m_DrawStateData.primitiveRestartEnable = graphicsState.primitiveRestart;
	m_DrawStateData.patchControlPoints = graphicsState.patchControlPoints;
	m_DrawStateData.depthClampEnable = graphicsState.depthClamp;
	m_DrawStateData.rasterizerDiscardEnable = graphicsState.rasterizerDiscard;
	m_DrawStateData.depthBiasEnable = graphicsState.depthBias;
	m_DrawStateData.depthBiasConstantFactor = graphicsState.depthBiasConstantFactor;
	m_DrawStateData.depthBiasClamp = graphicsState.depthBiasClamp;
	m_DrawStateData.depthBiasSlopeFactor = graphicsState.depthBiasSlopeFactor;
	m_DrawStateData.lineWidth = graphicsState.lineWidth;
	m_DrawStateData.alphaToCoverageEnable = graphicsState.alphaToCoverage;
	m_DrawStateData.alphaToOneEnable = graphicsState.alphaToOne;
	m_DrawStateData.enableAlphaBlend = graphicsState.enableAlphaBlend ? VK_TRUE : VK_FALSE;
	m_DrawStateData.enableDecalBlend = graphicsState.enableDecalBlend ? VK_TRUE : VK_FALSE;
	m_DrawStateData.enableAdditiveBlend = graphicsState.enableAdditiveBlend ? VK_TRUE : VK_FALSE;
	m_DrawStateData.additiveBlendAttachmentMask = graphicsState.additiveBlendAttachmentMask;
	m_DrawStateData.enablePremultipliedAlphaBlend = graphicsState.enablePremultipliedAlphaBlend ? VK_TRUE : VK_FALSE;
	m_ColorAttachmentCount = graphicsState.colorAttachmentCount;
	m_ColorWriteMask = graphicsState.colorWriteMask;
	m_ColorAttachmentBlends = graphicsState.colorAttachmentBlends;
	SyncPipelineGraphicsStateDesc();
	TriggerReCreateGraphicsPipeline();
}

void VansGraphics::VansGraphicsShader::SetPolygonMode(VkPolygonMode mode)
{
	m_DrawStateData.polygonMode = mode;
	SyncPipelineGraphicsStateDesc();
}

void VansGraphics::VansGraphicsShader::SyncPipelineGraphicsStateDesc()
{
    ++m_DrawPipelineGeneration;
	VansGraphicsPipelineStateDesc& graphicsState = m_PipelineProgramDesc.graphicsState;
	graphicsState.depthTest = m_DrawStateData.depthTestEnable;
	graphicsState.depthWrite = m_DrawStateData.depthWriteEnable;
	graphicsState.depthCompareOp = m_DrawStateData.depthCompareOp;
	graphicsState.depthBoundsTest = m_DrawStateData.depthBoundsTestEnable;
	graphicsState.stencilTest = m_DrawStateData.stencilTestEnable;
	graphicsState.stencilFront = m_DrawStateData.front;
	graphicsState.stencilBack = m_DrawStateData.back;
	graphicsState.minDepthBounds = m_DrawStateData.minDepthBounds;
	graphicsState.maxDepthBounds = m_DrawStateData.maxDepthBounds;
	graphicsState.cullMode = m_DrawStateData.cullMode;
	graphicsState.polygonMode = m_DrawStateData.polygonMode;
	graphicsState.frontFace = m_DrawStateData.frontFace;
	graphicsState.primitiveTopology = m_DrawStateData.primitiveTopology;
	graphicsState.primitiveRestart = m_DrawStateData.primitiveRestartEnable;
	graphicsState.patchControlPoints = m_DrawStateData.patchControlPoints;
	graphicsState.depthClamp = m_DrawStateData.depthClampEnable;
	graphicsState.rasterizerDiscard = m_DrawStateData.rasterizerDiscardEnable;
	graphicsState.depthBias = m_DrawStateData.depthBiasEnable;
	graphicsState.depthBiasConstantFactor = m_DrawStateData.depthBiasConstantFactor;
	graphicsState.depthBiasClamp = m_DrawStateData.depthBiasClamp;
	graphicsState.depthBiasSlopeFactor = m_DrawStateData.depthBiasSlopeFactor;
	graphicsState.lineWidth = m_DrawStateData.lineWidth;
	graphicsState.alphaToCoverage = m_DrawStateData.alphaToCoverageEnable;
	graphicsState.alphaToOne = m_DrawStateData.alphaToOneEnable;
	graphicsState.colorAttachmentCount = m_ColorAttachmentCount;
	graphicsState.colorWriteMask = m_ColorWriteMask;
	graphicsState.colorAttachmentBlends = m_ColorAttachmentBlends;
	graphicsState.enableAlphaBlend = m_DrawStateData.enableAlphaBlend == VK_TRUE;
	graphicsState.enableDecalBlend = m_DrawStateData.enableDecalBlend == VK_TRUE;
	graphicsState.enableAdditiveBlend = m_DrawStateData.enableAdditiveBlend == VK_TRUE;
	graphicsState.additiveBlendAttachmentMask = m_DrawStateData.additiveBlendAttachmentMask;
	graphicsState.enablePremultipliedAlphaBlend = m_DrawStateData.enablePremultipliedAlphaBlend == VK_TRUE;
    if(m_MaterialPassBinding)RefreshMaterialPassBinding();
}

void InitAttachmentBlendStates(std::vector<VkPipelineColorBlendAttachmentState>& states, bool enableDeferred, bool enableAlphaBlend = false, bool enableDecalBlend = false, bool enableAdditiveBlend = false, bool enablePremultipliedAlphaBlend = false, int explicitCount = -1, uint32_t additiveBlendAttachmentMask = 0)
{
	// 显式指定颜色附件数量（如水面 GBuffer 的 2 个附件）：生成 count 个不混合、写入 RGBA 的 state
	if (explicitCount == 0)
	{
		states.clear();
		return;
	}

	if (explicitCount > 0)
	{
		VkPipelineColorBlendAttachmentState disabledState =
		{
			VK_FALSE,
			 VK_BLEND_FACTOR_ONE,
			 VK_BLEND_FACTOR_ONE,
			 VK_BLEND_OP_ADD,
			 VK_BLEND_FACTOR_ONE,
			 VK_BLEND_FACTOR_ONE,
			 VK_BLEND_OP_ADD,
			 VK_COLOR_COMPONENT_R_BIT |
			 VK_COLOR_COMPONENT_G_BIT |
			 VK_COLOR_COMPONENT_B_BIT |
			 VK_COLOR_COMPONENT_A_BIT
		};
		VkPipelineColorBlendAttachmentState additiveState = disabledState;
		additiveState.blendEnable = VK_TRUE;
		states.resize(static_cast<size_t>(explicitCount), disabledState);
		if (enableAdditiveBlend)
		{
			for (int i = 0; i < explicitCount; ++i)
			{
				if (additiveBlendAttachmentMask == 0 || (additiveBlendAttachmentMask & (1u << i)) != 0)
					states[static_cast<size_t>(i)] = additiveState;
			}
		}
		return;
	}

	if (enableDeferred)
	{
		states.resize(4,
			{
				false,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_OP_ADD,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_OP_ADD,
				 VK_COLOR_COMPONENT_R_BIT |
				 VK_COLOR_COMPONENT_G_BIT |
				 VK_COLOR_COMPONENT_B_BIT |
				 VK_COLOR_COMPONENT_A_BIT
			});
	}
	else if (enableDecalBlend)
    {
        // RGB 在黑底上累积为预乘值，每种属性独立保存 coverage。
        states.assign(3, { VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA,
            VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
            VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT });
    }
	else if (enableAlphaBlend)
	{
		// Standard alpha blending: srcColor * srcAlpha + dstColor * (1 - srcAlpha)
		states =
		{
			 {
				VK_TRUE,
				 VK_BLEND_FACTOR_SRC_ALPHA,
				 VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
				 VK_BLEND_OP_ADD,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
				 VK_BLEND_OP_ADD,
				 VK_COLOR_COMPONENT_R_BIT |
				 VK_COLOR_COMPONENT_G_BIT |
				 VK_COLOR_COMPONENT_B_BIT |
				 VK_COLOR_COMPONENT_A_BIT
			 }
		};
	}
	else if (enablePremultipliedAlphaBlend)
	{
		states =
		{
			 {
				VK_TRUE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
				 VK_BLEND_OP_ADD,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
				 VK_BLEND_OP_ADD,
				 VK_COLOR_COMPONENT_R_BIT |
				 VK_COLOR_COMPONENT_G_BIT |
				 VK_COLOR_COMPONENT_B_BIT |
				 VK_COLOR_COMPONENT_A_BIT
			 }
		};
	}
	else if (enableAdditiveBlend)
	{
		states =
		{
			 {
				VK_TRUE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_OP_ADD,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_OP_ADD,
				 VK_COLOR_COMPONENT_R_BIT |
				 VK_COLOR_COMPONENT_G_BIT |
				 VK_COLOR_COMPONENT_B_BIT |
				 VK_COLOR_COMPONENT_A_BIT
			 }
		};
	}
	else
	{
		states = 
		{
			 {
				false,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_OP_ADD,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_FACTOR_ONE,
				 VK_BLEND_OP_ADD,
				 VK_COLOR_COMPONENT_R_BIT |
				 VK_COLOR_COMPONENT_G_BIT |
				 VK_COLOR_COMPONENT_B_BIT |
				 VK_COLOR_COMPONENT_A_BIT
			 }
		};
	}
}

void VansGraphics::VansGraphicsShader::InitGraphicsPipelinInfo(GlobalStateData& global_state_data)
{
	bool enableDeferred = m_SupportMRTOutput;

	//便利所有的module data来创建params
	for (auto& shader_module_data : m_ShaderModuleDataMap)
	{
		ShaderStageParameters shader_stage_params =
		{
			shader_module_data.first,
			shader_module_data.second.m_ShaderModule,
			"main",
			nullptr
		};
		m_GraphicsPipelineCreateInfo.shader_stage_params.push_back(shader_stage_params);
	}

	m_GraphicsPipelineCreateInfo.input_assembly_state_create_info =
	{
		 VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		 nullptr,
		 0,
		 m_DrawStateData.primitiveTopology,
		 m_DrawStateData.primitiveRestartEnable
	};

	m_GraphicsPipelineCreateInfo.tessellation_state_create_info =
	{
		 VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO,
		 nullptr,
		 0,
		 m_DrawStateData.patchControlPoints
	};

	m_GraphicsPipelineCreateInfo.rasterization_state_create_info =
	{
		 VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		 nullptr,
		 0,
		 m_DrawStateData.depthClampEnable,
		 m_DrawStateData.rasterizerDiscardEnable,
		 m_DrawStateData.polygonMode,
		 m_DrawStateData.cullMode,
		 m_DrawStateData.frontFace,
		 m_DrawStateData.depthBiasEnable,
		 m_DrawStateData.depthBiasConstantFactor,
		 m_DrawStateData.depthBiasClamp,
		 m_DrawStateData.depthBiasSlopeFactor,
		 m_DrawStateData.lineWidth
	};

	m_GraphicsPipelineCreateInfo.multisample_state_create_info =
	{
		 VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		 nullptr,
		 0,
		 global_state_data.rasterizationSamples,
		 //是否支持fs在每个sample位置invocation，shader中可以通过sampleId
		 global_state_data.sampleShadingEnable,
		 global_state_data.minSampleShading,
		 global_state_data.pSampleMask,
		 m_DrawStateData.alphaToCoverageEnable,
		 m_DrawStateData.alphaToOneEnable
	};

	m_GraphicsPipelineCreateInfo.stencil_test_parameters =
	{
		 VK_STENCIL_OP_KEEP,
		 VK_STENCIL_OP_KEEP,
		 VK_STENCIL_OP_KEEP,
		 VK_COMPARE_OP_ALWAYS,
		 0,
		 0,
		 0
	};

	m_GraphicsPipelineCreateInfo.depth_and_stencil_state_create_info =
	{
		 VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
		 nullptr,
		 0,
		 m_DrawStateData.depthTestEnable,
		 m_DrawStateData.depthWriteEnable,
		 m_DrawStateData.depthCompareOp,
		 m_DrawStateData.depthBoundsTestEnable,
		 m_DrawStateData.stencilTestEnable,
		 m_DrawStateData.front,
		 m_DrawStateData.back,
		 m_DrawStateData.minDepthBounds,
		 m_DrawStateData.maxDepthBounds
	};

	//需要根据deferred的模式，设置每个rt的blend state，不然shader写不到对应的rt上
	
	InitAttachmentBlendStates(m_GraphicsPipelineCreateInfo.attachment_blend_states, enableDeferred, m_DrawStateData.enableAlphaBlend, m_DrawStateData.enableDecalBlend, m_DrawStateData.enableAdditiveBlend, m_DrawStateData.enablePremultipliedAlphaBlend, m_ColorAttachmentCount, m_DrawStateData.additiveBlendAttachmentMask);
	for (auto& state : m_GraphicsPipelineCreateInfo.attachment_blend_states)
		state.colorWriteMask = m_ColorWriteMask;
    for (size_t i = 0; i < m_ColorAttachmentBlends.size(); ++i)
    {
        auto& state = m_GraphicsPipelineCreateInfo.attachment_blend_states.at(i);
        const auto& blend = m_ColorAttachmentBlends[i];
        if (blend == "disabled") continue;
        state.blendEnable = VK_TRUE;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        if (blend == "alpha")
        {
            state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            state.dstColorBlendFactor = state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            state.colorBlendOp = state.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        else
        {
            state.srcColorBlendFactor = state.dstColorBlendFactor = state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            state.colorBlendOp = state.alphaBlendOp = blend == "max" ? VK_BLEND_OP_MAX : VK_BLEND_OP_MIN;
        }
    }
}

bool VansGraphics::VansGraphicsShader::CreateGraphicsPipeline(VkDevice& logic_device, GlobalStateData& global_state_data)
{
	m_PipelineProgramDesc.kind = VansPipelineProgramKind::Graphics;
	m_PipelineProgramDesc.pushConstantSize = m_PushConstantSize;

	std::shared_ptr<VansVKGraphicsPipeline> pipeline = std::make_shared<VansVKGraphicsPipeline>();
	bool result = pipeline->CreateGraphicsPipelineInfo(logic_device, m_GraphicsPipelineCreateInfo, global_state_data, m_VkGraphicsPipelineCreateInfo);
	if (!result)
	{
		VANS_LOG_ERROR("create graphics pipeline info failed");
		return false;
	}

	if (std::shared_ptr<VansVKGraphicsPipeline> cachedPipeline = VansPipelineRegistry::Get().FindGraphicsPipeline(pipeline->GetDescriptorKey()))
	{
		m_GraphicsPipeline = cachedPipeline;
		return true;
	}

	result = pipeline->CreateGraphicsPipeline(logic_device, m_VkGraphicsPipelineCreateInfo);
	if (!result)
	{
		return false;
	}

	m_GraphicsPipeline = VansPipelineRegistry::Get().StoreGraphicsPipeline(pipeline);
	return true;
}

void VansGraphics::VansGraphicsShader::TriggerReCreateGraphicsPipeline()
{
	std::lock_guard<std::mutex> lock(m_GraphicsPipelineMutex);
    ++m_DrawPipelineGeneration;
    for(auto& context:m_DrawBindingContexts)
        for(auto& binding:context->bindings)if(binding)*binding={};
	m_GraphicsPipeline.reset();
	m_LastGraphicsPipelineVariant = nullptr;
	m_GraphicsPipelineVariants.clear();
	m_GraphicsPipelineCreateInfo.Clear();
}
void VansGraphics::VansGraphicsShader::RetireRenderPassPipelineVariants(VkRenderPass renderPass)
{
	std::lock_guard<std::mutex> lock(m_GraphicsPipelineMutex);
    for(auto& context:m_DrawBindingContexts)if(context->key.renderPass==renderPass)
    {
        context->preparedGeneration=0;
        std::fill(context->bindingGenerations.begin(),context->bindingGenerations.end(),0);
        for(auto& binding:context->bindings)if(binding)*binding={};
    }
	for (auto it = m_GraphicsPipelineVariants.begin(); it != m_GraphicsPipelineVariants.end();)
	{
		if (it->second.identity.runtimeDesc.renderPass != renderPass) { ++it; continue; }
		if (m_LastGraphicsPipelineVariant == &it->second) m_LastGraphicsPipelineVariant = nullptr;
		if (m_GraphicsPipeline == it->second.pipeline) m_GraphicsPipeline.reset();
		it = m_GraphicsPipelineVariants.erase(it);
	}
}


VansGraphics::VansVKComputePipeline* VansGraphics::VansComputeShader::GetComputePipeline(VkDevice& logic_device, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts)
{
	m_PipelineProgramDesc.kind = VansPipelineProgramKind::Compute;
	m_PipelineProgramDesc.pushConstantSize = m_PushConstantSize;
	const uint32_t pushConstantSize = m_PushConstantSize > 0
		? static_cast<uint32_t>(m_PushConstantSize) : 0;
	const uint64_t variantHash = VansPipelineDescriptorBuilder::BuildVariantHash(
		m_PipelineProgramDesc,
		VK_NULL_HANDLE,
		0,
		descriptorset_layouts,
		pushConstantSize,
		nullptr,
		nullptr,
		VK_SAMPLE_COUNT_1_BIT,
		VK_FALSE);

	auto matchesRequest = [&](const ComputePipelineVariantEntry& entry)
	{
		return entry.identity.hash == variantHash &&
			VansPipelineDescriptorBuilder::MatchesVariant(
				entry.identity,
				m_PipelineProgramDesc,
				VK_NULL_HANDLE,
				0,
				descriptorset_layouts,
				pushConstantSize,
				nullptr,
				nullptr,
				VK_SAMPLE_COUNT_1_BIT,
				VK_FALSE);
	};

	if (m_LastComputePipelineVariant != nullptr && matchesRequest(*m_LastComputePipelineVariant))
	{
		m_ComputePipeline = m_LastComputePipelineVariant->pipeline;
		return m_ComputePipeline.get();
	}

	const auto variantRange = m_ComputePipelineVariants.equal_range(variantHash);
	for (auto it = variantRange.first; it != variantRange.second; ++it)
	{
		if (!matchesRequest(it->second))
			continue;
		m_LastComputePipelineVariant = &it->second;
		m_ComputePipeline = it->second.pipeline;
		return m_ComputePipeline.get();
	}

	bool result = CreateComputePipeline(logic_device, descriptorset_layouts);
	if (!result)
	{
		VANS_LOG_ERROR("create compute pipeline failed");
		return NULL;
	}

	VansPipelineVariantIdentity identity;
	identity.hash = variantHash;
	identity.shaderBinaryHash = m_PipelineProgramDesc.shaderBinaryHash;
	identity.pushConstantSize = m_PipelineProgramDesc.pushConstantSize;
	identity.runtimeDesc = VansPipelineDescriptorBuilder::BuildRuntimeDesc(
		descriptorset_layouts, pushConstantSize);
	ComputePipelineVariantEntry entry{ std::move(identity), m_ComputePipeline };
	auto inserted = m_ComputePipelineVariants.emplace(variantHash, std::move(entry));
	m_LastComputePipelineVariant = &inserted->second;
	return m_ComputePipeline.get();
}

bool VansGraphics::VansComputeShader::CreateComputePipeline(VkDevice& logic_device, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts)
{
	m_PipelineProgramDesc.kind = VansPipelineProgramKind::Compute;
	m_PipelineProgramDesc.pushConstantSize = m_PushConstantSize;

	std::map<VkShaderStageFlagBits, ShaderModuleData>::iterator it = m_ShaderModuleDataMap.find(VK_SHADER_STAGE_COMPUTE_BIT);
	if (it == m_ShaderModuleDataMap.end())
	{
		return false;
	}
	VkPipelineShaderStageCreateInfo compute_shader_stage =
	{
		 VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 nullptr,
		 0,
		 VK_SHADER_STAGE_COMPUTE_BIT,
		 it->second.m_ShaderModule,
		 "main",
		 nullptr
	};

	int pushConstRangeCount = 0;
	VkPushConstantRange* pushConstRangePtr = nullptr;
	VkPushConstantRange pushConstantRange = {};
	if (m_PushConstantSize > 0)
	{
		pushConstantRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		pushConstantRange.offset = 0;
		pushConstantRange.size = m_PushConstantSize;
		pushConstRangePtr = &pushConstantRange;
		pushConstRangeCount = 1;
	}

	const VansPipelineRuntimeDesc runtimeDesc = VansPipelineDescriptorBuilder::BuildRuntimeDesc(
		descriptorset_layouts,
		m_PushConstantSize > 0 ? static_cast<uint32_t>(m_PushConstantSize) : 0);
	const VansPipelineDescriptorKey key = VansPipelineDescriptorBuilder::BuildPipelineKey(m_PipelineProgramDesc, runtimeDesc);
	if (std::shared_ptr<VansVKComputePipeline> cachedPipeline = VansPipelineRegistry::Get().FindComputePipeline(key))
	{
		m_ComputePipeline = cachedPipeline;
		return true;
	}

	std::shared_ptr<VansVKComputePipeline> pipeline = std::make_shared<VansVKComputePipeline>();
	const bool result = pipeline->CreateComputePipeline(logic_device, compute_shader_stage, descriptorset_layouts, pushConstRangeCount, pushConstRangePtr, &m_PipelineProgramDesc);
	if (!result)
	{
		return false;
	}

	m_ComputePipeline = VansPipelineRegistry::Get().StoreComputePipeline(pipeline);
	return true;
}

VansGraphics::VansVKRayTracingPipeline* VansGraphics::VansRayTracingShader::GetRayTracingPipeline(VansVKDevice* device, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts)
{
    m_LogicDevice=device->GetLogicDevice();
    m_PipelineProgramDesc.kind=VansPipelineProgramKind::RayTracing;
    m_PipelineProgramDesc.pushConstantSize=m_PushConstantSize;
    const auto pushSize=m_PushConstantSize>0?static_cast<std::uint32_t>(m_PushConstantSize):0;
    const auto hash=VansPipelineDescriptorBuilder::BuildVariantHash(m_PipelineProgramDesc,VK_NULL_HANDLE,0,
        descriptorset_layouts,pushSize,nullptr,nullptr,VK_SAMPLE_COUNT_1_BIT,VK_FALSE);
    const auto matches=[&](const RayTracingVariant& variant)
    {
        return variant.identity.hash==hash && VansPipelineDescriptorBuilder::MatchesVariant(variant.identity,
            m_PipelineProgramDesc,VK_NULL_HANDLE,0,descriptorset_layouts,pushSize,nullptr,nullptr,VK_SAMPLE_COUNT_1_BIT,VK_FALSE);
    };
    if(m_LastRayTracingVariant && matches(*m_LastRayTracingVariant))
    {
        m_VansVkRayTracingPipeline=m_LastRayTracingVariant->pipeline;
        return m_VansVkRayTracingPipeline.get();
    }
    const auto range=m_RayTracingVariants.equal_range(hash);
    for(auto it=range.first;it!=range.second;++it)if(matches(it->second))
    {
        m_LastRayTracingVariant=&it->second;m_VansVkRayTracingPipeline=it->second.pipeline;
        return m_VansVkRayTracingPipeline.get();
    }
    // A candidate owns both the pipeline and its SBT. Failure leaves all
    // previously published layout variants alive and usable for rollback.
    auto pipeline=CreateRayTracingPipeline(device,descriptorset_layouts);
    if(!pipeline){VANS_LOG_ERROR("create raytracing pipeline/SBT failed");return nullptr;}
    VansPipelineVariantIdentity identity;
    identity.hash=hash;identity.shaderBinaryHash=m_PipelineProgramDesc.shaderBinaryHash;
    identity.pushConstantSize=m_PushConstantSize;
    identity.runtimeDesc=VansPipelineDescriptorBuilder::BuildRuntimeDesc(descriptorset_layouts,pushSize);
    const auto inserted=m_RayTracingVariants.emplace(hash,RayTracingVariant{std::move(identity),pipeline});
    m_LastRayTracingVariant=&inserted->second;m_VansVkRayTracingPipeline=std::move(pipeline);
    return m_VansVkRayTracingPipeline.get();
}

bool VansGraphics::VansRayTracingShader::CreateShaderBindingTable(VansVKDevice* device,VansVKRayTracingPipeline& pipeline)
{
	//Shader Binding Table(SBT) : 
	//the structure that makes this runtime shader selection possible.
	//This is essentially a table of opaque shader handles(probably device addresses), 
	//analagous to a C++ vtable

	// 定义SBT条目大小
	//注意这里要和property 里面的对齐值对齐，并且要和pipeLine中的stage顺序对齐
	const uint32_t raygenCount = 1;
	const uint32_t missCount = 1;
	const uint32_t hitCount = 1;
	const uint32_t groupCount = raygenCount + missCount + hitCount;


	auto properties = device->GetRayTracingProperties();
	uint32_t handleSize = properties.shaderGroupHandleSize;

	// The SBT (buffer) need to have starting groups to be aligned and handles in the group to be aligned.
	uint32_t handleSizeAligned = AlignUp(handleSize, properties.shaderGroupHandleAlignment);
	
	pipeline.m_RaygenShaderBindingTable.stride = AlignUp(handleSizeAligned, properties.shaderGroupBaseAlignment);
	pipeline.m_RaygenShaderBindingTable.size = pipeline.m_RaygenShaderBindingTable.stride;  // The size member of pRayGenShaderBindingTable must be equal to its stride member
	
	pipeline.m_MissShaderBindingTable.stride = handleSizeAligned;
	pipeline.m_MissShaderBindingTable.size = AlignUp(missCount * handleSizeAligned, properties.shaderGroupBaseAlignment);
	
	pipeline.m_HitShaderBindingTable.stride = handleSizeAligned;
	pipeline.m_HitShaderBindingTable.size = AlignUp(hitCount * handleSizeAligned, properties.shaderGroupBaseAlignment);

	if (!pipeline.m_ShaderBindingTable.CreatVulkanBuffer(
		pipeline.m_Device,
		pipeline.m_RaygenShaderBindingTable.size + 
		pipeline.m_MissShaderBindingTable.size + 
		pipeline.m_HitShaderBindingTable.size +
		pipeline.m_CallableShaderBindingTable.size,
		VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return false;

	//从pipeline中获取handle的数据
	std::vector<uint8_t> handles(groupCount * handleSize);

	// 获取所有着色器组句柄
	VkResult result = pipeline.GetShaderGroupHandles(
		pipeline.m_Device,
		0,
		groupCount,
		groupCount * handleSize,
		handles.data());
	if (result != VK_SUCCESS)
	{
		VANS_LOG_ERROR("Could not get ray tracing shader group handles. VkResult: " << result);
		return false;
	}

	uint8_t* handleData = handles.data();
	VkDeviceSize offset = 0;
	if (!pipeline.m_ShaderBindingTable.SetBufferData(handleData, offset, handleSize)) return false;
	handleData += handleSize;
	offset = pipeline.m_RaygenShaderBindingTable.size;
	//miss
	for (uint32_t i = 0; i < missCount; i++)
	{
		if (!pipeline.m_ShaderBindingTable.SetBufferData(handleData, offset, handleSize)) return false;
		handleData += handleSize;
		offset += pipeline.m_MissShaderBindingTable.stride;
	}

	offset = pipeline.m_RaygenShaderBindingTable.size + pipeline.m_MissShaderBindingTable.size;
	// Hit
	for (uint32_t i = 0; i < hitCount; i++)
	{
		if (!pipeline.m_ShaderBindingTable.SetBufferData(handleData, offset, handleSize)) return false;
		handleData += handleSize;
		offset += pipeline.m_HitShaderBindingTable.stride;
	}

	const VkDeviceAddress sbtAddress = pipeline.m_ShaderBindingTable.GetDeviceAddress(pipeline.m_Device);
	if (sbtAddress == 0) return false;

	// 射线生成区域
	pipeline.m_RaygenShaderBindingTable.deviceAddress = sbtAddress;

	// 未命中区域
	pipeline.m_MissShaderBindingTable.deviceAddress = sbtAddress +
		pipeline.m_RaygenShaderBindingTable.size;

	// 命中区域
	pipeline.m_HitShaderBindingTable.deviceAddress =
		pipeline.m_MissShaderBindingTable.deviceAddress + 
		pipeline.m_MissShaderBindingTable.size;
	return true;
}

std::shared_ptr<VansGraphics::VansVKRayTracingPipeline> VansGraphics::VansRayTracingShader::CreateRayTracingPipeline(VansVKDevice* device, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts)
{
    VkDevice logic_device=device->GetLogicDevice();
	std::vector<VkRayTracingShaderGroupCreateInfoKHR> shaderGroupCreateInfo;
	std::vector<VkPipelineShaderStageCreateInfo> rayTracingStages;

	// 一个 GI program 使用一个 raygen、一个 miss 和一个三角形 hit group。any-hit、
	// closest-hit 必须进入同一个 hit group；把它们拆成两个 group 会令 any-hit 永远
	// 不会在 SBT 选中的 closest-hit group 上执行。显式顺序也避免 unordered_map
	// 迭代顺序改变 SBT group 索引。
	const std::array<VkShaderStageFlagBits, 5> stageOrder =
	{
		VK_SHADER_STAGE_RAYGEN_BIT_KHR,
		VK_SHADER_STAGE_MISS_BIT_KHR,
		VK_SHADER_STAGE_ANY_HIT_BIT_KHR,
		VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
		VK_SHADER_STAGE_INTERSECTION_BIT_KHR
	};
	std::unordered_map<VkShaderStageFlagBits, uint32_t> stageIndices;
	for (const VkShaderStageFlagBits stageBit : stageOrder)
	{
		const auto it = m_ShaderModuleDataMap.find(stageBit);
		if (it == m_ShaderModuleDataMap.end())
			continue;

		VkPipelineShaderStageCreateInfo stage{};
		stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stage.stage = stageBit;
		stage.module = it->second.m_ShaderModule;
		stage.pName = "main";
		stageIndices.emplace(stageBit, static_cast<uint32_t>(rayTracingStages.size()));
		rayTracingStages.push_back(stage);
	}

	const auto raygenIt = stageIndices.find(VK_SHADER_STAGE_RAYGEN_BIT_KHR);
	const auto missIt = stageIndices.find(VK_SHADER_STAGE_MISS_BIT_KHR);
	const auto closestHitIt = stageIndices.find(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR);
	if (raygenIt == stageIndices.end() || missIt == stageIndices.end())
	{
		VANS_LOG_ERROR("Ray tracing program is missing required raygen or miss stage");
		return {};
	}

	VkRayTracingShaderGroupCreateInfoKHR raygenGroup{};
	raygenGroup.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
	raygenGroup.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
	raygenGroup.generalShader = raygenIt->second;
	raygenGroup.closestHitShader = VK_SHADER_UNUSED_KHR;
	raygenGroup.anyHitShader = VK_SHADER_UNUSED_KHR;
	raygenGroup.intersectionShader = VK_SHADER_UNUSED_KHR;
	shaderGroupCreateInfo.push_back(raygenGroup);

	VkRayTracingShaderGroupCreateInfoKHR missGroup{};
	missGroup.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
	missGroup.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
	missGroup.generalShader = missIt->second;
	missGroup.closestHitShader = VK_SHADER_UNUSED_KHR;
	missGroup.anyHitShader = VK_SHADER_UNUSED_KHR;
	missGroup.intersectionShader = VK_SHADER_UNUSED_KHR;
	shaderGroupCreateInfo.push_back(missGroup);

	VkRayTracingShaderGroupCreateInfoKHR hitGroup{};
	hitGroup.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
	hitGroup.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
	hitGroup.generalShader = VK_SHADER_UNUSED_KHR;
	// 纯遮挡程序通过 miss 返回可见，不需要 closest-hit 阶段。
	hitGroup.closestHitShader = closestHitIt != stageIndices.end() ? closestHitIt->second : VK_SHADER_UNUSED_KHR;
	hitGroup.anyHitShader = VK_SHADER_UNUSED_KHR;
	hitGroup.intersectionShader = VK_SHADER_UNUSED_KHR;
	if (const auto anyHitIt = stageIndices.find(VK_SHADER_STAGE_ANY_HIT_BIT_KHR); anyHitIt != stageIndices.end())
		hitGroup.anyHitShader = anyHitIt->second;
	if (const auto intersectionIt = stageIndices.find(VK_SHADER_STAGE_INTERSECTION_BIT_KHR); intersectionIt != stageIndices.end())
		hitGroup.intersectionShader = intersectionIt->second;
	shaderGroupCreateInfo.push_back(hitGroup);

	int pushConstRangeCount = 0;
	VkPushConstantRange* pushConstRangePtr = nullptr;
	VkPushConstantRange pushConstantRange = {};
	if (m_PushConstantSize > 0)
	{
		pushConstantRange.stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
			VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR;
		pushConstantRange.offset = 0;
		pushConstantRange.size = m_PushConstantSize;
		pushConstRangePtr = &pushConstantRange;
		pushConstRangeCount = 1;
	}

	m_PipelineProgramDesc.kind = VansPipelineProgramKind::RayTracing;
	m_PipelineProgramDesc.pushConstantSize = m_PushConstantSize;

	const VansPipelineRuntimeDesc runtimeDesc = VansPipelineDescriptorBuilder::BuildRuntimeDesc(
		descriptorset_layouts,
		m_PushConstantSize > 0 ? static_cast<uint32_t>(m_PushConstantSize) : 0);
	const VansPipelineDescriptorKey key = VansPipelineDescriptorBuilder::BuildPipelineKey(m_PipelineProgramDesc, runtimeDesc);
	if (std::shared_ptr<VansVKRayTracingPipeline> cachedPipeline = VansPipelineRegistry::Get().FindRayTracingPipeline(key))
	{
		return cachedPipeline;
	}

	std::shared_ptr<VansVKRayTracingPipeline> pipeline = std::make_shared<VansVKRayTracingPipeline>();
	const bool result = pipeline->CreateRayTracingPipeline(logic_device, shaderGroupCreateInfo, rayTracingStages, descriptorset_layouts, pushConstRangeCount, pushConstRangePtr, &m_PipelineProgramDesc);
	if (!result)
	{
		return {};
	}

	if(!CreateShaderBindingTable(device,*pipeline))return {};
    return VansPipelineRegistry::Get().StoreRayTracingPipeline(pipeline);
}
