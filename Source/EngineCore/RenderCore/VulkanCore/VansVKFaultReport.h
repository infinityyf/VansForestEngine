#pragma once

#include <vulkan/vulkan.h>
#include <cstdio>
#include <memory>
#include <new>
#include <sstream>
#include <string>

namespace VansGraphics
{
// Save exactly the returned bytes. A saved payload can still be partial or undecodable.
inline const char* WriteVulkanFaultBinary(const char* path, const void* bytes, size_t size,
    decltype(&std::fwrite) write = &std::fwrite)
{
    FILE* file = nullptr;
    if (fopen_s(&file, path, "wbx") != 0) return "create-failed";
    const auto written = write(bytes, 1, size, file);
    const bool closed = std::fclose(file) == 0;
    return written == size && closed ? "saved" : "write-failed";
}

// Keep the single lost-device query even when binary capture is requested.
// A short or failed dump must never suppress the address report or trigger a retry.
inline std::string ReadVulkanFaultOnce(VkDevice device, VkResult status, PFN_vkGetDeviceFaultInfoEXT& query,
    const char* dumpPath = nullptr)
{
    if (status != VK_ERROR_DEVICE_LOST || !device || !query) return {};
    const auto read = query;
    query = nullptr;
    VkDeviceFaultAddressInfoEXT addresses[16]{};
    VkDeviceFaultVendorInfoEXT vendors[4]{};
    VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    counts.addressInfoCount = 16;
    counts.vendorInfoCount = 4;
    VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
    info.pAddressInfos = addresses;
    info.pVendorInfos = vendors;
    constexpr size_t limit = 16u << 20;
    const bool capture = dumpPath && *dumpPath;
    std::unique_ptr<unsigned char[]> binary(capture ? new (std::nothrow) unsigned char[limit]() : nullptr);
    counts.vendorBinarySize = binary ? limit : 0;
    info.pVendorBinaryData = binary.get();
    const auto result = read(device, &counts, &info);
    std::ostringstream out;
    out << "result=" << result;
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) return out.str();
    info.description[VK_MAX_DESCRIPTION_SIZE-1] = 0;
    out << " partial=" << (result == VK_INCOMPLETE) << " description=" << info.description;
    for (uint32_t i = 0; i < counts.addressInfoCount && i < 16; ++i)
        out << " [type=" << addresses[i].addressType << " address=0x" << std::hex
            << addresses[i].reportedAddress << std::dec << " precision=" << addresses[i].addressPrecision << "]";
    for (uint32_t i = 0; i < counts.vendorInfoCount && i < 4; ++i)
    {
        vendors[i].description[VK_MAX_DESCRIPTION_SIZE-1] = 0;
        out << " [vendor=" << vendors[i].description << " code=" << vendors[i].vendorFaultCode
            << " data=" << vendors[i].vendorFaultData << "]";
    }
    if (capture)
    {
        const auto bytes = counts.vendorBinarySize;
        out << " [vendorBytes=" << bytes << " capture=";
        if (!binary) out << "allocation-failed";
        else if (!bytes) out << "empty";
        else if (bytes > limit) out << "invalid-size";
        else out << WriteVulkanFaultBinary(dumpPath, binary.get(), static_cast<size_t>(bytes));
        out << " path=" << dumpPath << "]";
    }
    return out.str();
}
}
