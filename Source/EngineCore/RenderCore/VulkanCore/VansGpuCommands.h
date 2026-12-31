#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
class VansScene;
class VansTexture;

struct VansGpuResourceDesc
{
    // buffer 仅使用 bytes，纹理使用尺寸与格式。
    std::uint32_t width = 0, height = 0, bytes = 0;
    std::string format, semantic;
    bool storage = false, sampled = false, readback = false;
};
struct VansGpuResource;
using VansGpuHandle = std::shared_ptr<const VansGpuResource>;

struct VansGpuRange
{
    std::uint32_t x = 0, y = 0, width = 0, height = 0, offset = 0, size = 0;
};
struct VansGpuResult
{
    enum class State { Pending, Complete, Failed };
    State state = State::Pending;
    std::string error, format;
    VansGpuRange range;
    std::uint32_t rowPitch = 0;
    std::vector<std::uint8_t> data;
};
using VansGpuTicket = std::shared_ptr<const VansGpuResult>;

struct VansKernelField
{
    std::string name, type, format;
    std::uint32_t binding = 0, offset = 0, stride = 0, count = 1;
    bool read = false, write = false;
};
class VansComputeInstance
{
public:
    struct Data;
    explicit VansComputeInstance(std::shared_ptr<Data> data);
    const std::vector<VansKernelField>& Fields() const;
    std::array<std::uint32_t, 3> ThreadGroupSizes() const;
    bool Set(const std::string& name, const std::string& type, const std::vector<double>& values, std::string& error);
    bool Bind(const std::string& name, VansGpuHandle resource, std::string& error);
private:
    friend class VansGpuCommands;
    std::shared_ptr<Data> m_Data;
};

// 资源由世界持有，向外只交付不透明引用。按命令冻结参数、描述符和在途资源。
class VansGpuCommands final
{
public:
    explicit VansGpuCommands(VansScene& scene);
    ~VansGpuCommands();
    VansGpuHandle OpenOutput(const std::string& key, std::string& error);
    VansGpuHandle Create(const VansGpuResourceDesc& desc, std::string& error);
    std::shared_ptr<VansComputeInstance> CreateInstance(const std::string& guid, const std::string& kernel, std::string& error);
    VansGpuTicket Dispatch(const VansComputeInstance& instance, std::array<std::uint32_t, 3> groups, std::string& error);
    VansGpuTicket ReadbackAsync(VansGpuHandle resource, VansGpuRange range, std::string& error);
    VansTexture* SampledTexture(const VansGpuHandle& resource, const std::string& semantic) const;
    void Poll();
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
