#pragma once

#include "VansRenderBounds.h"
#include <vulkan/vulkan_core.h>
#include <optional>
#include <string>
#include <vector>

namespace VansGraphics
{
class VansScene;
class VansMesh;
class VansMaterial;
class VansGraphicsShader;

enum class VansDrawMode { Auto, Single, Instanced };
struct VansStampInput
{
    enum class Kind { Foot, Tire };
    Kind kind = Kind::Foot;
    float depth = 0, phaseStart = 0, phaseEnd = 0, load = 0;
};
struct VansDrawElement
{
    glm::mat4 transform{1.0f};
    std::optional<glm::mat4> previous;
    std::optional<VansStampInput> stamp;
};
struct VansDrawRequest
{
    std::string mesh, material;
    std::optional<std::uint32_t> submesh;
    VansDrawMode mode = VansDrawMode::Auto;
    std::vector<VansDrawElement> instances;
    bool castShadows = true;
    std::uint64_t sceneEpoch = 0;
    const VansScene* world = nullptr;
};

struct VansFrameMeshDraw
{
    VansMesh* mesh = nullptr;
    VansGraphicsShader *gbuffer = nullptr, *cascade = nullptr, *punctual = nullptr;
    VkDescriptorSetLayout textureLayout = VK_NULL_HANDLE;
    VkDescriptorSet textureSet = VK_NULL_HANDLE;
    std::int32_t materialIndex = -1;
    std::uint32_t orderGroup = 0;
    VansRenderBounds bounds;
    glm::mat4 transform{1}, previous{1};
    bool history = false;
};
struct VansFrameDrawStats
{
    std::uint32_t accepted = 0, rejected = 0, instances = 0, draws = 0, stampCount = 0, stampDraws = 0;
};
struct VansFrameDrawSnapshot
{
    std::vector<VansFrameMeshDraw> meshes;
    VansFrameDrawStats stats;
};
struct VansProjectRenderPassFrameInput;
class VansFrameDraws final
{
public:
    static constexpr unsigned Capacity = 4096;
    void Begin();
    bool CanDraw(VansScene& scene, const VansDrawRequest& request, std::string& error) const;
    bool SubmitDraw(VansScene& scene, const VansDrawRequest& request, std::string& error);
    void Seal(VansFrameDrawSnapshot& output, VansProjectRenderPassFrameInput& passes);
    bool Uses(const VansMaterial& material) const;
private:
    struct Request
    {
        VansMesh* mesh = nullptr;
        VansMaterial* material = nullptr;
        bool stamp = false, shadows = false, automatic = false;
        std::uint32_t group = 0;
        std::vector<VansDrawElement> instances;
    };
    bool Resolve(VansScene&, const VansDrawRequest&, Request&, std::string&) const;
    std::vector<Request> m_Requests;
    VansFrameDrawStats m_Stats;
    bool m_Closed = true;
};
}
