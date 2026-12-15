#include "../EngineCore/MediaCore/VansMediaDecodeSession.h"
#include "../EngineCore/Util/VansFileFingerprint.h"
#include <filesystem>
#include <iostream>
#include <set>

// 同一个输入目录交给两个独立链接的后端。按名称输出 PCM 指纹，比较时不依赖分块边界。
int wmain(int argc, wchar_t** argv)
{
    namespace fs = std::filesystem;
    using namespace VansEngine;
    if (argc != 2) return 2;
    std::set<fs::path> paths;
    for (const auto& file : fs::directory_iterator(argv[1]))
        if (file.path().extension() == ".flac") paths.insert(file.path());
    if (paths.empty()) return 3;
    for (const auto& path : paths)
    {
        Vans::VansReadFileLease input;
        if (Vans::VansOpenRead(path, input)) return 4;
        for (const int channels : {1, 2})
        {
            std::string error;
            VansMediaDecodeSession decoder;
            if (!decoder.OpenAudio(path, channels, 48000, error, nullptr, input) ||
                decoder.GetSampleRate() != 48000 || decoder.GetChannels() != channels)
            {
                std::cerr << path << ": " << error << '\n';
                return 5;
            }
            std::vector<std::int16_t> chunk;
            std::uint64_t digest = Vans::VANS_FNV1A64_OFFSET_BASIS, count = 0;
            for (;;)
            {
                const auto status = decoder.DecodeAudioChunk(4096, chunk, error);
                if (status == VansMediaDecodeStatus::Failed)
                {
                    std::cerr << path << ": " << error << '\n';
                    return 6;
                }
                digest = Vans::ContinueMemoryFnv1a64(digest, chunk.data(), chunk.size() * sizeof(chunk[0]));
                count += chunk.size();
                if (status == VansMediaDecodeStatus::EndOfStream) break;
                if (chunk.empty()) return 7;
            }
            if (!count || count % channels) return 8;
            std::cout << path.filename().u8string() << ' ' << channels << ' ' << count << ' ' << digest << '\n';
        }
    }
    return 0;
}
