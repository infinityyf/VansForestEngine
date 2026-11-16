#include "VansAssimpFileReader.h"
#include "../../IOCore/VansReadFile.h"

#include <assimp/cfileio.h>
#include <assimp/cimport.h>
#include <cstring>
#include <limits>
#include <mutex>
#include <type_traits>
#include <utility>

namespace Vans
{
namespace
{
using SignedOffset = std::make_signed_t<size_t>;
constexpr auto MaxCursor = static_cast<size_t>(std::numeric_limits<SignedOffset>::max());

// Assimp 的 C 接口在 DLL 中共享最后一次导入失败的消息。
std::mutex g_AssimpImportMutex;

struct VansAssimpReadStream
{
    explicit VansAssimpReadStream(VansReadFileLease lease) : file(std::move(lease)) {}

    static VansAssimpReadStream& State(aiFile* stream)
    {
        return *reinterpret_cast<VansAssimpReadStream*>(stream->UserData);
    }

    static size_t Read(aiFile* stream, char* destination, size_t itemSize, size_t itemCount)
    {
        auto& state = State(stream);
        const auto size = Size(stream);
        if (!destination || !itemSize || !itemCount || state.cursor >= size) return 0;
        const size_t available = size - state.cursor;
        const size_t bytes = itemCount > available / itemSize ? available : itemSize * itemCount;
        if (VansReadAt(state.file, state.cursor, destination, bytes)) return 0;
        state.cursor += bytes;
        return bytes / itemSize;
    }

    static size_t Write(aiFile*, const char*, size_t, size_t) { return 0; }
    static void Flush(aiFile*) {}
    static size_t Tell(aiFile* stream) { return State(stream).cursor; }
    static size_t Size(aiFile* stream) { return static_cast<size_t>(State(stream).file.Size()); }

    static aiReturn Seek(aiFile* stream, size_t offset, aiOrigin origin)
    {
        auto& state = State(stream);
        size_t base;
        switch (origin)
        {
        case aiOrigin_SET: base = 0; break;
        case aiOrigin_CUR: base = state.cursor; break;
        case aiOrigin_END: base = Size(stream); break;
        default: return AI_FAILURE;
        }

        // Assimp 把相对 seek 的负偏移转换成 size_t。
        if (offset > MaxCursor)
        {
            const size_t distance = size_t{0} - offset;
            if (distance > base) return AI_FAILURE;
            state.cursor = base - distance;
        }
        else
        {
            if (offset > MaxCursor - base) return AI_FAILURE;
            state.cursor = base + offset;
        }
        return AI_SUCCESS;
    }

    VansReadFileLease file;
    size_t cursor = 0;
    aiFile callbacks{Read, Write, Tell, Size, Seek, Flush, reinterpret_cast<char*>(this)};
};
}

struct VansAssimpIOState
{
    static aiFile* Open(aiFileIO* io, const char* name, const char* mode) noexcept
    {
        if (!name || !*name || !mode || mode[0] != 'r' || std::strchr(mode, '+')) return nullptr;
        try
        {
            const auto& state = *reinterpret_cast<VansAssimpIOState*>(io->UserData);
            // 相对 sidecar 路径以选定模型的目录为根，保留 SDK 提供的原生绝对路径。
            const auto path = (state.sourceRoot / std::filesystem::u8path(name)).lexically_normal();
            VansReadFileLease file;
            if (VansOpenRead(path, file) || file.Size() > MaxCursor) return nullptr;
            return &(new VansAssimpReadStream(std::move(file)))->callbacks;
        }
        catch (...)
        {
            return nullptr;
        }
    }

    static void Close(aiFileIO*, aiFile* stream)
    {
        delete &VansAssimpReadStream::State(stream);
    }

    std::filesystem::path sourceRoot;
    aiFileIO callbacks{Open, Close, reinterpret_cast<char*>(this)};
};

VansAssimpFileReader::VansAssimpFileReader() = default;

VansAssimpFileReader::~VansAssimpFileReader()
{
    aiReleaseImport(m_Scene);
}

const aiScene* VansAssimpFileReader::ReadFile(const std::filesystem::path& path, unsigned flags)
{
    aiReleaseImport(std::exchange(m_Scene, nullptr));
    m_Error.clear();
    const auto source = std::filesystem::absolute(path).lexically_normal();
    m_IO = std::make_unique<VansAssimpIOState>();
    m_IO->sourceRoot = source.parent_path();
    // Debug 和 Release 使用同一个 Assimp DLL。C 回调避免 STL 对象跨 DLL 边界。
    std::lock_guard<std::mutex> lock(g_AssimpImportMutex);
    m_Scene = aiImportFileEx(source.u8string().c_str(), flags, &m_IO->callbacks);
    if (!m_Scene) m_Error = aiGetErrorString();
    return m_Scene;
}

const aiScene* VansAssimpFileReader::ApplyPostProcessing(unsigned flags)
{
    if (!m_Scene) return nullptr;
    // C API 在处理失败时释放其原场景。只保留返回的所有权。
    m_Scene = aiApplyPostProcessing(m_Scene, flags);
    if (!m_Scene) m_Error = "Assimp post-processing failed";
    return m_Scene;
}
}
