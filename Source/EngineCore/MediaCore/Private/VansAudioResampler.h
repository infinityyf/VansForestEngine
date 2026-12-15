#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

extern "C"
{
#include <libswresample/swresample.h>
}

namespace VansEngine
{
// 两个媒体后端共用同一套声道映射、采样率转换和尾帧清空规则。
class VansAudioResampler
{
public:
    bool Open(AVChannelLayout& input, AVSampleFormat format, int rate,
              int channels, int outputRate, std::string& error)
    {
        AVChannelLayout output{};
        av_channel_layout_default(&output, channels);
        SwrContext* context = nullptr;
        const int result = swr_alloc_set_opts2(&context, &output, AV_SAMPLE_FMT_S16,
            outputRate, &input, format, rate, 0, nullptr);
        av_channel_layout_uninit(&output);
        m_Context.reset(context);
        if (result < 0 || !context || swr_init(context) < 0)
        {
            error = "Audio resampler initialization failed";
            return false;
        }
        m_Channels = channels;
        return true;
    }

    bool Reset(std::string& error)
    {
        if (!m_Context || swr_init(m_Context.get()) >= 0) return true;
        error = "Audio resampler reset failed";
        return false;
    }

    // 空输入冲洗剩余采样。返回新增帧数，负值表示错误。
    int Append(const std::uint8_t** data, int frames, std::vector<std::int16_t>& samples,
               std::string& error)
    {
        const int capacity = swr_get_out_samples(m_Context.get(), frames);
        if (capacity < 0)
        {
            error = "Audio resampler could not size its output";
            return -1;
        }
        const auto start = samples.size();
        samples.resize(start + static_cast<std::size_t>(capacity) * m_Channels);
        auto* output = reinterpret_cast<std::uint8_t*>(samples.data() + start);
        const int converted = swr_convert(m_Context.get(), &output, capacity, data, frames);
        if (converted < 0)
        {
            samples.resize(start);
            error = "Audio resampler conversion failed";
            return -1;
        }
        samples.resize(start + static_cast<std::size_t>(converted) * m_Channels);
        return converted;
    }

private:
    struct Release { void operator()(SwrContext* p) const { swr_free(&p); } };
    std::unique_ptr<SwrContext, Release> m_Context;
    int m_Channels = 0;
};
}
