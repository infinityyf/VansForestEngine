#include "VansAudioCooker.h"

#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/VansDerivedArtifactLayout.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../AssetCore/Storage/VansJsonFileStorage.h"
#include "../MediaCore/VansMediaDecodeSession.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>

extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/intreadwrite.h>
}

namespace Vans
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;

struct Pcm
{
    int channels;
    int rate;
    int frames;
};

// Only canonical PCM16 mono/stereo. Extra RIFF chunks (e.g. smpl, cue), other
// sample widths, non-PCM and very large inputs retain their original bytes.
constexpr std::size_t HeaderSize = 44;
bool PlainWave(const std::array<std::uint8_t, HeaderSize>& h, std::uint64_t size, Pcm& pcm)
{
    const auto* p = h.data();
    if (size <= HeaderSize || size > 256ull * 1024 * 1024 ||
        std::memcmp(p, "RIFF", 4) || AV_RL32(p + 4) != size - 8 ||
        std::memcmp(p + 8, "WAVEfmt ", 8) || AV_RL32(p + 16) != 16 ||
        AV_RL16(p + 20) != 1 || AV_RL16(p + 34) != 16 ||
        std::memcmp(p + 36, "data", 4) || AV_RL32(p + 40) != size - HeaderSize)
        return false;
    const int channels = AV_RL16(p + 22);
    const auto rate = AV_RL32(p + 24);
    const int stride = 2 * channels;
    if (channels < 1 || channels > 2 || !rate || rate > 65535 ||
        AV_RL16(p + 32) != stride || AV_RL32(p + 28) != rate * stride ||
        (size - HeaderSize) % stride != 0)
        return false;
    pcm = {channels, static_cast<int>(rate), static_cast<int>((size - HeaderSize) / stride)};
    return true;
}

void Check(int code)
{
    if (code >= 0) return;
    char message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, message, sizeof(message));
    throw std::runtime_error(std::string("FLAC encoding failed: ") + message);
}

struct Encoder
{
    AVCodecContext* codec = nullptr;
    AVFormatContext* mux = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();

    ~Encoder()
    {
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        if (mux && mux->pb)
        {
            std::uint8_t* bytes = nullptr;
            avio_close_dyn_buf(mux->pb, &bytes);
            av_free(bytes);
            mux->pb = nullptr;
        }
        avformat_free_context(mux);
    }

    std::string Encode(const Pcm& pcm, const char* samples)
    {
        const auto* flac = avcodec_find_encoder(AV_CODEC_ID_FLAC);
        if (!flac) throw std::runtime_error("FLAC encoder unavailable");
        codec = avcodec_alloc_context3(flac);
        if (!codec || !frame || !packet) throw std::bad_alloc();
        codec->sample_fmt = AV_SAMPLE_FMT_S16;
        codec->sample_rate = pcm.rate;
        codec->time_base = {1, pcm.rate};
        codec->compression_level = 8;
        av_channel_layout_default(&codec->ch_layout, pcm.channels);
        Check(avcodec_open2(codec, flac, nullptr));
        if (codec->frame_size <= 0) throw std::runtime_error("Invalid FLAC frame size");
        Check(avformat_alloc_output_context2(&mux, nullptr, "flac", nullptr));
        mux->metadata_header_padding = 0;
        mux->flags |= AVFMT_FLAG_BITEXACT;
        auto* stream = avformat_new_stream(mux, nullptr);
        if (!stream) throw std::bad_alloc();
        stream->time_base = codec->time_base;
        Check(avcodec_parameters_from_context(stream->codecpar, codec));
        Check(avio_open_dyn_buf(&mux->pb));
        Check(avformat_write_header(mux, nullptr));

        frame->format = codec->sample_fmt;
        frame->sample_rate = pcm.rate;
        frame->nb_samples = codec->frame_size;
        Check(av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout));
        Check(av_frame_get_buffer(frame, 0));
        for (int offset = 0;;)
        {
            const int count = (std::min)(codec->frame_size, pcm.frames - offset);
            if (count)
            {
                Check(av_frame_make_writable(frame));
                frame->pts = offset;
                frame->nb_samples = count;
                const int stride = pcm.channels * 2;
                std::memcpy(frame->data[0], samples + offset * stride, count * stride);
                offset += count;
            }
            Check(avcodec_send_frame(codec, count ? frame : nullptr));
            for (;;)
            {
                const int status = avcodec_receive_packet(codec, packet);
                if (status == AVERROR_EOF || (count && status == AVERROR(EAGAIN))) break;
                Check(status);
                av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
                Check(av_write_frame(mux, packet));
                av_packet_unref(packet);
            }
            if (!count) break;
        }
        Check(av_write_trailer(mux));
        std::uint8_t* bytes = nullptr;
        const int size = avio_close_dyn_buf(mux->pb, &bytes);
        mux->pb = nullptr;
        std::unique_ptr<std::uint8_t, decltype(&av_free)> owned(bytes, av_free);
        Check(size);
        if (!bytes || !size) throw std::runtime_error("Empty FLAC output");
        return {reinterpret_cast<const char*>(bytes), static_cast<std::size_t>(size)};
    }
};

bool Verify(const fs::path& path, const Pcm& pcm, const std::string& wave, std::string& error)
{
    VansEngine::VansMediaDecodeSession decoder;
    if (!decoder.OpenAudio(path, 0, 0, error)) return false;
    if (decoder.GetChannels() != pcm.channels || decoder.GetSampleRate() != pcm.rate)
    {
        error = "FLAC changed the sample rate or channel count";
        return false;
    }
    std::size_t offset = HeaderSize;
    std::vector<std::int16_t> samples;
    for (;;)
    {
        const auto status = decoder.DecodeAudioChunk(8192, samples, error);
        if (status == VansEngine::VansMediaDecodeStatus::Failed) return false;
        const auto size = samples.size() * sizeof(std::int16_t);
        if (size > wave.size() - offset || (size && std::memcmp(wave.data() + offset, samples.data(), size)))
            break;
        offset += size;
        if (status == VansEngine::VansMediaDecodeStatus::EndOfStream)
        {
            if (offset == wave.size()) return true;
            break;
        }
    }
    error = "FLAC verification failed: decoded PCM differs from the source";
    return false;
}
}

bool CookLosslessWave(const VansAssetRecord& source, const fs::path& artifactRoot,
    bool allowCook, VansCookedAudio& result, std::string& error)
{
    result = {};
    if (_wcsicmp(source.sourcePath.extension().c_str(), L".wav") != 0)
        return true;
    try
    {
        const auto artifact = VansDerivedArtifactLayout::ImportedRuntimeCache(
            artifactRoot, VansAssetType::Audio, source.guid);
        if (!artifact) throw std::runtime_error("Invalid audio cache destination");
        auto stamp = artifact.path;
        stamp += ".json";
        Json index;
        std::string issue;
        VansFileFingerprint cached;
        if (VansJsonFileStorage::Read(stamp, index, issue) && index.is_object() &&
            index.contains("sourceHash") && index.at("sourceHash").is_number_unsigned() &&
            index.at("sourceHash") == source.sourceHash &&
            index.contains("artifactHash") && index.at("artifactHash").is_number_unsigned() &&
            ComputeFileFingerprint(artifact.path, cached, &issue) &&
            index.at("artifactHash") == cached.contentHash)
        {
            result = {artifact.path, cached.contentHash};
            return true;
        }

        VansReadFileLease file;
        if (const auto open = VansOpenRead(source.sourcePath, file))
            throw std::runtime_error(open.Message());
        std::array<std::uint8_t, HeaderSize> header{};
        if (file.Size() < header.size()) return true;
        if (!VansFileStorage::ReadByteRange(file, source.sourcePath, 0, header.data(), header.size(), error))
            return false;
        Pcm pcm{};
        if (!PlainWave(header, file.Size(), pcm)) return true;
        if (!allowCook) throw std::runtime_error("Missing or stale lossless audio cache");
        std::string wave;
        VansFileReadSnapshot input;
        if (!VansFileStorage::ReadAllBytes(file, source.sourcePath, wave, error, file.Size(), &input))
            return false;
        if (input.fingerprint.contentHash != source.sourceHash || wave.size() != file.Size() ||
            std::memcmp(wave.data(), header.data(), HeaderSize))
            throw std::runtime_error("Audio source changed after indexing");
        auto bytes = Encoder{}.Encode(pcm, wave.data() + HeaderSize);
        const auto hash = ComputeMemoryFnv1a64(bytes.data(), bytes.size());
        VansStagedFileTransaction transaction;
        VansStagedFile stage;
        if (!VansFileStorage::StageWriteBytes(artifact.path, bytes, stage, error)) return false;
        const auto staged = stage.temporaryPath;
        transaction.Add(std::move(stage));
        if (!Verify(staged, pcm, wave, error)) return false;
        const Json identity = {{"sourceHash", source.sourceHash}, {"artifactHash", hash}};
        VansStagedFile receipt;
        if (!VansJsonFileStorage::StageWrite(stamp, identity, receipt, error)) return false;
        transaction.Add(std::move(receipt));
        if (!transaction.Publish(error)) return false;
        result = {artifact.path, hash};
        return true;
    }
    catch (const std::exception& ex)
    {
        error = ex.what();
        return false;
    }
}
}
