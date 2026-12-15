#include "VansMediaDecodeSession.h"
#include "Private/VansAudioResampler.h"

#include <algorithm>
#include <array>
#include <cmath>

// 只接受 Cooker 生成的原生 FLAC。所有读取经过同一个 IOCore 租约。
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_IMPLEMENTATION
#include <dr_flac.h>

namespace VansEngine
{
struct VansMediaDecodeState
{
    std::string bytes;
    std::unique_ptr<drflac, decltype(&drflac_close)> decoder{nullptr, drflac_close};
    VansAudioResampler resampler;
    const std::atomic<bool>* stop = nullptr;
    int channels = 0;
    int rate = 0;
    std::uint64_t remaining = 0;
};

VansMediaDecodeSession::VansMediaDecodeSession() = default;
VansMediaDecodeSession::~VansMediaDecodeSession() = default;

bool VansMediaDecodeSession::OpenAudio(const std::filesystem::path& path, int channels, int rate,
    std::string& error, const std::atomic<bool>* stop, const Vans::VansReadFileLease& input)
{
    Close();
    error.clear();
    if (path.extension() != ".flac" || !input)
    {
        error = "Compact runtime requires a packaged FLAC input";
        return false;
    }
    auto state = std::make_unique<VansMediaDecodeState>();
    if (const auto io = Vans::VansReadAll(input, state->bytes, 272ull * 1024 * 1024))
    {
        error = "Cannot read cooked FLAC: " + io.Message();
        return false;
    }
    if (state->bytes.compare(0, 4, "fLaC") == 0)
        state->decoder.reset(drflac_open_memory(state->bytes.data(), state->bytes.size(), nullptr));
    const auto* stream = state->decoder.get();
    if (!stream || stream->bitsPerSample != 16 || stream->channels < 1 || stream->channels > 2 ||
        !stream->sampleRate || stream->sampleRate > 65535 || !stream->totalPCMFrameCount ||
        stream->totalPCMFrameCount > (256ull << 20) / (2 * stream->channels))
    {
        error = "Invalid or unsupported cooked PCM16 FLAC stream";
        return false;
    }
    state->channels = channels > 0 ? channels : stream->channels;
    state->rate = rate > 0 ? rate : stream->sampleRate;
    state->remaining = stream->totalPCMFrameCount;
    state->stop = stop;
    AVChannelLayout layout{};
    av_channel_layout_default(&layout, stream->channels);
    const bool ready = state->resampler.Open(layout, AV_SAMPLE_FMT_S16, stream->sampleRate,
        state->channels, state->rate, error);
    av_channel_layout_uninit(&layout);
    if (!ready) return false;
    m_State = std::move(state);
    return true;
}

VansMediaDecodeStatus VansMediaDecodeSession::DecodeAudioChunk(int frames,
    std::vector<std::int16_t>& samples, std::string& error)
{
    samples.clear();
    error.clear();
    if (!m_State)
    {
        error = "Audio media session is not open";
        return VansMediaDecodeStatus::Failed;
    }
    auto& state = *m_State;
    std::array<drflac_int16, 4096 * 2> pcm;
    const auto target = static_cast<std::size_t>(std::max(1, frames)) * state.channels;
    while (samples.size() < target)
    {
        if (state.stop && state.stop->load(std::memory_order_relaxed))
            return VansMediaDecodeStatus::EndOfStream;
        const auto count = std::min<std::uint64_t>(4096, state.remaining);
        if (count && drflac_read_pcm_frames_s16(state.decoder.get(), count, pcm.data()) != count)
        {
            error = "Truncated or corrupt cooked FLAC";
            return VansMediaDecodeStatus::Failed;
        }
        state.remaining -= count;
        const auto* data = reinterpret_cast<const std::uint8_t*>(pcm.data());
        const int converted = state.resampler.Append(count ? &data : nullptr, static_cast<int>(count), samples, error);
        if (converted < 0) return VansMediaDecodeStatus::Failed;
        if (!count && !converted) return VansMediaDecodeStatus::EndOfStream;
    }
    return VansMediaDecodeStatus::FrameReady;
}

bool VansMediaDecodeSession::Seek(double seconds, std::string& error)
{
    error.clear();
    if (!m_State || !std::isfinite(seconds))
    {
        error = "Invalid FLAC seek";
        return false;
    }
    auto* stream = m_State->decoder.get();
    const auto frame = static_cast<std::uint64_t>(std::clamp(seconds, 0.0, GetDuration()) * stream->sampleRate);
    if (!drflac_seek_to_pcm_frame(stream, frame))
    {
        error = "FLAC seek failed";
        return false;
    }
    m_State->remaining = stream->totalPCMFrameCount - frame;
    return m_State->resampler.Reset(error);
}

bool VansMediaDecodeSession::Reset(std::string& error) { return Seek(0, error); }
void VansMediaDecodeSession::Close() { m_State.reset(); }
bool VansMediaDecodeSession::IsOpen() const { return m_State != nullptr; }
int VansMediaDecodeSession::GetChannels() const { return m_State ? m_State->channels : 0; }
int VansMediaDecodeSession::GetSampleRate() const { return m_State ? m_State->rate : 0; }
double VansMediaDecodeSession::GetDuration() const
{
    return m_State ? static_cast<double>(m_State->decoder->totalPCMFrameCount) /
        m_State->decoder->sampleRate : 0;
}

bool VansMediaDecodeSession::OpenVideo(const std::filesystem::path&, std::string& error,
    const std::atomic<bool>*, const Vans::VansReadFileLease&)
{
    Close();
    error = "Video is not available in the compact runtime";
    return false;
}
int VansMediaDecodeSession::GetWidth() const { return 0; }
int VansMediaDecodeSession::GetHeight() const { return 0; }
VansMediaDecodeStatus VansMediaDecodeSession::DecodeVideoFrame(std::vector<std::uint8_t>& rgba,
    double& pts, VansMediaEndPolicy, std::string& error)
{
    rgba.clear();
    pts = 0;
    error = "Video is not available in the compact runtime";
    return VansMediaDecodeStatus::Failed;
}
}
