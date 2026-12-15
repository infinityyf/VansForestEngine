#include "VansTextureCooker.h"

#include "../Storage/VansFileStorage.h"
#include "../VansAssetDatabase.h"
#include "../VansTextureResidentMip.h"
#include "../VansDerivedArtifactLayout.h"
#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansFileFingerprint.h"

#include <algorithm>
#include <array>
#include <cwctype>
#include <cstring>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <glm/glm.hpp>

#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_DXT_IMPLEMENTATION
#include <stb_dxt.h>

namespace Vans
{
namespace
{
bool OpenCookedTexture(const std::filesystem::path& path, VansReadFileLease& file, std::string& error)
{
    if (const auto openError = VansOpenRead(path, file))
    {
        VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::ReadRange, path, false);
        error = "Cannot open cooked texture: " + path.u8string() + " (" + openError.Message() + ")";
        return false;
    }
    return true;
}

std::wstring LowerExtension(const std::filesystem::path& path)
{
    std::wstring extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t value) {
        return static_cast<wchar_t>(std::towlower(value));
    });
    return extension;
}

std::uint64_t TextureInputKey(const VansTextureAssetImportSettings& settings, std::uint64_t sourceHash)
{
    const auto format = VansTextureArtifact::SelectFormat(
        settings.channelCount, !settings.linear, settings.compressed);
    auto hash = ContinueUint64LittleEndianFnv1a64(sourceHash, static_cast<std::uint64_t>(format));
    hash = ContinueUint64LittleEndianFnv1a64(hash, settings.channelCount);
    hash = ContinueUint64LittleEndianFnv1a64(hash, !settings.linear);
    hash = ContinueMemoryFnv1a64(hash, settings.mips.filter.data(), settings.mips.filter.size());
    if (settings.mips.filter == "normal" || settings.mips.filter == "normalCoverage")
        hash = ContinueUint64LittleEndianFnv1a64(hash, 1); // Vector filter revision.
    hash = ContinueUint64LittleEndianFnv1a64(hash, settings.mips.atlasColumns);
    hash = ContinueUint64LittleEndianFnv1a64(hash, settings.mips.atlasRows);
    // Full chains are reusable at every resident limit. Single-level images bake that selection.
    if (!settings.mipmapped)
    {
        hash = ContinueUint64LittleEndianFnv1a64(hash, settings.mipmapped);
        hash = ContinueUint64LittleEndianFnv1a64(hash, settings.maxResidentDimension);
    }
    return hash ? hash : 1;
}

void DilateCoveredAttributes(std::vector<uint8_t>& pixels,int width,int height,int columns,int rows)
{
    if(width<columns||height<rows)return;
    const int tileWidth=width/columns,tileHeight=height/rows;
    std::vector<uint8_t> valid(size_t(width)*height);
    for(size_t i=0;i<valid.size();++i)valid[i]=pixels[i*4+3]>0;
    for(int pass=0;pass<2;++pass)
    {
        auto next=pixels;auto nextValid=valid;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        {
            const size_t i=size_t(y)*width+x;if(valid[i])continue;
            constexpr int dx[]={1,-1,0,0},dy[]={0,0,1,-1};
            for(int neighbour=0;neighbour<4;++neighbour)
            {
                const int px=x+dx[neighbour],py=y+dy[neighbour];
                if(px<0||py<0||px>=width||py>=height||px/tileWidth!=x/tileWidth||py/tileHeight!=y/tileHeight)continue;
                const size_t source=size_t(py)*width+px;if(!valid[source])continue;
                for(int channel=0;channel<3;++channel)next[i*4+channel]=pixels[source*4+channel];
                nextValid[i]=1;break;
            }
        }
        pixels.swap(next);valid.swap(nextValid);
    }
}

void EncodeNormal(std::uint8_t* pixel, glm::vec3 n)
{
    const float length2 = glm::dot(n, n);
    n = length2 > 1.e-4f ? n / std::sqrt(length2) : glm::vec3(0, 0, 1);
    for (int c = 0; c < 3; ++c)
        pixel[c] = static_cast<std::uint8_t>(std::lround((n[c] + 1.f) * 127.5f));
}

void EncodeTangentNormal(std::uint8_t* pixel, const glm::vec3& n)
{
    EncodeNormal(pixel, n);
    // B=0 is the Vulkan missing component for RG views, reserved for reconstructing Z.
    if (pixel[2] == 0) pixel[2] = 1;
    pixel[3] = 255;
}

void PrepareTangentNormals(std::vector<std::uint8_t>& rgba, bool xy)
{
    for (std::size_t i = 0; i < rgba.size(); i += 4)
    {
        auto* pixel = rgba.data() + i;
        auto n = glm::vec3(pixel[0], pixel[1], pixel[2]) / 127.5f - 1.f;
        if (xy) n.z = std::max(0.f, n.z);
        EncodeTangentNormal(pixel, n);
    }
}

// Filter unit vectors before dropping Z. Integer area weights also include the
// last row/column of odd-sized images, independent of the source alpha.
std::vector<std::uint8_t> DownsampleTangentNormals(const std::uint8_t* source, int width, int height)
{
    const int w = std::max(1, width / 2);
    const int h = std::max(1, height / 2);
    std::vector<std::uint8_t> output(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
    {
        const std::int64_t top = std::int64_t(y) * height, bottom = top + height;
        for (int x = 0; x < w; ++x)
        {
            const std::int64_t left = std::int64_t(x) * width, right = left + width;
            glm::vec3 sum(0);
            for (auto j = top / h; j * h < bottom; ++j)
            {
                const float wy = float(std::min(bottom, (j + 1) * h) - std::max(top, j * h));
                for (auto i = left / w; i * w < right; ++i)
                {
                    const float wx = float(std::min(right, (i + 1) * w) - std::max(left, i * w));
                    const auto* p = source + (j * width + i) * 4;
                    sum += (glm::vec3(p[0], p[1], p[2]) - 127.5f) * (wx * wy);
                }
            }
            EncodeTangentNormal(output.data() + (std::size_t(y) * w + x) * 4,
                sum / (127.5f * width * height));
        }
    }
    return output;
}

std::vector<std::uint8_t> DownsampleRGBA8(const std::uint8_t* source, int width, int height,
    bool srgbColor, bool normal, bool linearCoverage)
{
    const int outputWidth = std::max(1, width / 2);
    const int outputHeight = std::max(1, height / 2);
    std::vector<std::uint8_t> result(
        static_cast<std::size_t>(outputWidth) * static_cast<std::size_t>(outputHeight) * 4u);

    auto sample = [&](int x, int y) -> const std::uint8_t* {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return source + (static_cast<std::size_t>(y) * width + x) * 4u;
    };

    for (int y = 0; y < outputHeight; ++y)
    {
        for (int x = 0; x < outputWidth; ++x)
        {
            const std::uint8_t* p00 = sample(x * 2, y * 2);
            const std::uint8_t* p10 = sample(x * 2 + 1, y * 2);
            const std::uint8_t* p01 = sample(x * 2, y * 2 + 1);
            const std::uint8_t* p11 = sample(x * 2 + 1, y * 2 + 1);
            std::uint8_t* output = result.data() + (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
            for (int channel = (normal || linearCoverage) ? 3 : 0; channel < 4; ++channel)
            {
                if(srgbColor && channel<3) {
                    const auto linear=[](float c){c/=255.f;return c<=.04045f?c/12.92f:std::pow((c+.055f)/1.055f,2.4f);};
                    const float c=(linear(p00[channel])+linear(p10[channel])+linear(p01[channel])+linear(p11[channel]))*.25f;
                    const float encoded=c<=.0031308f?c*12.92f:1.055f*std::pow(c,1.f/2.4f)-.055f;
                    output[channel]=static_cast<uint8_t>(std::lround(std::clamp(encoded,0.f,1.f)*255.f));
                } else output[channel] = static_cast<std::uint8_t>(
                    (static_cast<unsigned>(p00[channel]) + p10[channel] + p01[channel] + p11[channel]) >> 2);
            }
            if (normal || linearCoverage)
            {
                const std::uint8_t* samples[] = {p00, p10, p01, p11};
                const float weight = float(p00[3]) + p10[3] + p01[3] + p11[3];
                glm::vec3 value(0);
                for (const auto* pixel : samples)
                {
                    const auto v = glm::vec3(pixel[0], pixel[1], pixel[2]) / 255.f;
                    value += (normal ? v * 2.f - 1.f : v) * float(pixel[3]);
                }
                if (weight > 0) value /= weight;
                else value = normal ? glm::vec3(0, 0, 1) : glm::vec3(1);
                if (normal) EncodeNormal(output, value);
                else for (int c = 0; c < 3; ++c)
                    output[c] = static_cast<std::uint8_t>(std::lround(std::clamp(value[c], 0.f, 1.f) * 255.f));
            }
        }
    }
    return result;
}

std::vector<float> AlphaCoverage(const std::vector<uint8_t>& pixels,int width,int height,
    int columns,int rows,float threshold)
{
    std::vector<float> coverage(size_t(columns)*rows);
    const int tileWidth=width/columns,tileHeight=height/rows;
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        if(pixels[(size_t(y)*width+x)*4+3]/255.f>=threshold)
            coverage[size_t(y/tileHeight)*columns+x/tileWidth]+=1.f/(tileWidth*tileHeight);
    return coverage;
}
void PreserveAlphaCoverage(std::vector<uint8_t>& pixels,int width,int height,int columns,int rows,
    float threshold,const std::vector<float>& targets)
{
    const int tileWidth=width/columns,tileHeight=height/rows;
    if(tileWidth<1||tileHeight<1)return;
    for(int ty=0;ty<rows;++ty)for(int tx=0;tx<columns;++tx)
    {
        const float target=targets[size_t(ty)*columns+tx];if(target<=0)continue;
        const auto coverage=[&](float scale){int count=0;
            for(int y=0;y<tileHeight;++y)for(int x=0;x<tileWidth;++x)
                count+=pixels[(size_t(ty*tileHeight+y)*width+tx*tileWidth+x)*4+3]/255.f*scale>=threshold;
            return float(count)/(tileWidth*tileHeight);};
        float low=0,high=4;
        for(int i=0;i<12;++i){const float mid=(low+high)*.5f;if(coverage(mid)<target)low=mid;else high=mid;}
        const float scale=std::abs(coverage(low)-target)<std::abs(coverage(high)-target)?low:high;
        for(int y=0;y<tileHeight;++y)for(int x=0;x<tileWidth;++x) {
            auto& alpha=pixels[(size_t(ty*tileHeight+y)*width+tx*tileWidth+x)*4+3];
            alpha=static_cast<uint8_t>(std::lround(std::clamp(alpha*scale,0.f,255.f)));
        }
    }
}

std::vector<std::uint8_t> CompressBlocks(const std::uint8_t* source, int width, int height, VansCookedTextureFormat format)
{
    const bool shortBlock=format==VansCookedTextureFormat::BC1||format==VansCookedTextureFormat::BC4;
    const std::size_t blockBytes=shortBlock?8u:16u;
    const int blocksX = (width + 3) / 4;
    const int blocksY = (height + 3) / 4;
    std::vector<std::uint8_t> result(
        static_cast<std::size_t>(blocksX) * static_cast<std::size_t>(blocksY) * blockBytes);

    auto sample = [&](int x, int y) -> const std::uint8_t* {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return source + (static_cast<std::size_t>(y) * width + x) * 4u;
    };

    std::uint8_t block[16 * 4]{};
    std::uint8_t* output = result.data();
    for (int blockY = 0; blockY < blocksY; ++blockY)
    {
        for (int blockX = 0; blockX < blocksX; ++blockX)
        {
            for (int y = 0; y < 4; ++y)
            {
                for (int x = 0; x < 4; ++x)
                {
                    const std::uint8_t* pixel = sample(blockX * 4 + x, blockY * 4 + y);
                    std::memcpy(block + (y * 4 + x) * 4, pixel, 4);
                }
            }
            if(format==VansCookedTextureFormat::BC4)
            {
                std::uint8_t red[16];for(int i=0;i<16;++i)red[i]=block[i*4];
                stb_compress_bc4_block(output,red);
            }
            else if(format==VansCookedTextureFormat::BC5)
            {
                std::uint8_t rg[32];for(int i=0;i<16;++i){rg[i*2]=block[i*4];rg[i*2+1]=block[i*4+1];}
                stb_compress_bc5_block(output,rg);
            }
            else stb_compress_dxt_block(output,block,format==VansCookedTextureFormat::BC3?1:0,0);
            output += blockBytes;
        }
    }
    return result;
}

std::vector<std::uint8_t> PackUncompressed(
    const std::uint8_t* source,
    int width,
    int height,
    int channelCount)
{
    const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
    // RGB is stored in a portable RGBA image. Never expose a discarded source alpha.
    const int stride = channelCount == 3 ? 4 : channelCount;
    std::vector<std::uint8_t> result(pixelCount * stride);
    for (std::size_t pixel = 0; pixel < pixelCount; ++pixel)
    {
        std::memcpy(result.data() + pixel * stride, source + pixel * 4u, channelCount);
        if (channelCount == 3)
            result[pixel * stride + 3] = 255;
    }
    return result;
}

bool ReadHeaderAndTable(
    const VansReadFileLease& file,
    const std::filesystem::path& artifactPath,
    VansTextureArtifact::Header& header,
    std::vector<VansCookedTextureMip>& mips,
    std::string& error)
{
    std::array<char, VansTextureArtifact::HeaderBytes> bytes;
    if (!VansFileStorage::ReadByteRange(file, artifactPath, 0, bytes.data(), bytes.size(), error))
        return false;

    if (const char* invalid = VansTextureArtifact::DecodeHeader(bytes.data(), bytes.size(), file.Size(), header))
    {
        error = std::string(invalid) + ": " + artifactPath.string();
        return false;
    }

    std::vector<char> table(header.mipCount * VansTextureArtifact::MipEntryBytes);
    if (!VansFileStorage::ReadByteRange(file, artifactPath, header.tableOffset, table.data(), table.size(), error))
        return false;

    if (const char* invalid = VansTextureArtifact::DecodeMipTable(header, table.data(), table.size(), mips))
    {
        error = std::string(invalid) + ": " + artifactPath.string();
        return false;
    }
    return true;
}

bool HeaderMatches(const VansTextureArtifact::Header& actual, const VansTextureArtifact::Header& expected)
{
    return actual.format == expected.format &&
        actual.width == expected.width &&
        actual.height == expected.height &&
        actual.mipCount == expected.mipCount &&
        actual.inputKey == expected.inputKey &&
        actual.tableOffset == expected.tableOffset &&
        actual.dataOffset == expected.dataOffset &&
        actual.dataSize == expected.dataSize;
}

bool MipTableMatches(
    const std::vector<VansCookedTextureMip>& actual,
    const std::vector<VansCookedTextureMip>& expected)
{
    if (actual.size() != expected.size())
        return false;
    for (std::size_t index = 0; index < actual.size(); ++index)
    {
        if (actual[index].width != expected[index].width ||
            actual[index].height != expected[index].height ||
            actual[index].offset != expected[index].offset ||
            actual[index].size != expected[index].size)
        {
            return false;
        }
    }
    return true;
}

bool PublishArtifact(
    const std::filesystem::path& artifactPath,
    const VansTextureArtifact::Header& header,
    const std::vector<VansCookedTextureMip>& mips,
    const std::vector<std::uint8_t>& data,
    std::string& error)
{
    try
    {
        std::string bytes;
        bytes.reserve(VansTextureArtifact::HeaderBytes + mips.size() * VansTextureArtifact::MipEntryBytes + data.size());
        VansTextureArtifact::AppendMetadata(bytes, header, mips);
        if (!data.empty())
            bytes.append(reinterpret_cast<const char*>(data.data()), data.size());

        VansStagedFile stage;
        if (!VansFileStorage::StageWriteBytes(artifactPath, bytes, stage, error))
            return false;
        const std::filesystem::path stagedPath = stage.temporaryPath;

        VansStagedFileTransaction transaction;
        transaction.Add(std::move(stage));

        VansTextureArtifact::Header verification;
        std::vector<VansCookedTextureMip> verificationMips;
        {
            VansReadFileLease file;
            if (!OpenCookedTexture(stagedPath, file, error) ||
                !ReadHeaderAndTable(file, stagedPath, verification, verificationMips, error))
                return false;
        }
        if (!HeaderMatches(verification, header) || !MipTableMatches(verificationMips, mips))
        {
            error = "Cooked texture staged verification did not match source data: " + artifactPath.string();
            return false;
        }

        if (!transaction.Publish(error))
        {
            error = "Failed atomically publishing cooked texture: " + artifactPath.string() + " (" + error + ")";
            return false;
        }
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}
}

bool VansTextureCooker::EncodeSource(const std::string& bytes,
    const VansTextureAssetImportSettings& settings, VansCookedTextureData& result, std::string& error)
{
    error.clear();
    const int channels = settings.channelCount;
    auto format = VansTextureArtifact::SelectFormat(channels, !settings.linear, settings.compressed);
    if (format == VansCookedTextureFormat::Unknown || settings.precision != "low8")
    {
        error = "Unsupported texture precision, channels or color space for low8 encoding";
        return false;
    }
    const auto& filter = settings.mips.filter;
    const bool colorCoverage = filter == "colorCoverage";
    const bool tangentNormal = filter == "normal";
    const bool coverageNormal = filter == "normalCoverage";
    const bool normal = tangentNormal || coverageNormal;
    const bool linearCoverage = filter == "attributeCoverage";
    const int columns = settings.mips.atlasColumns;
    const int rows = settings.mips.atlasRows;
    int width = 0, height = 0, sourceChannels = 0;
    const auto* input = reinterpret_cast<const stbi_uc*>(bytes.data());
    if (bytes.empty() || bytes.size() > (std::numeric_limits<int>::max)() ||
        !stbi_info_from_memory(input, static_cast<int>(bytes.size()), &width, &height, &sourceChannels) ||
        width <= 0 || height <= 0 || std::uint64_t(width) * height * 4 > VansTextureArtifact::MaxPayloadBytes)
    {
        error = "Invalid or oversized texture source";
        return false;
    }
    if (normal && (!settings.linear || sourceChannels < 3 ||
        (channels != 4 && !(tangentNormal && channels == 2)) ||
        (tangentNormal && channels == 4 && settings.compressed)))
    {
        error = "Normals require linear RGB input and an XY, XYZ or coverage normal layout";
        return false;
    }
    if ((filter != "box" && !colorCoverage && !normal && !linearCoverage) ||
        columns < 1 || rows < 1 || width % columns || height % rows)
    {
        error = "Invalid texture mip filter or atlas layout";
        return false;
    }

    // Decode RGBA before selecting components. stb's one/two-channel requests convert RGB to luminance.
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> source(stbi_load_from_memory(
        input, static_cast<int>(bytes.size()), &width, &height, &sourceChannels, 4), stbi_image_free);
    if (!source)
    {
        error = "Cannot decode texture source";
        return false;
    }
    const auto baseBytes = static_cast<std::size_t>(width) * height * 4u;
    std::vector<std::uint8_t> rgba(source.get(), source.get() + baseBytes);
    source.reset();
    if (tangentNormal) PrepareTangentNormals(rgba, channels == 2);
    if (format == VansCookedTextureFormat::BC3 && !colorCoverage && !linearCoverage)
    {
        bool opaque = true;
        for (std::size_t i = 3; i < rgba.size(); i += 4)
            if (rgba[i] != 255) { opaque = false; break; }
        format = VansTextureArtifact::SelectFormat(channels, !settings.linear, settings.compressed, opaque);
    }

    const auto coverage = colorCoverage ? AlphaCoverage(rgba, width, height, columns, rows, .5f)
                                        : std::vector<float>{};
    if (coverageNormal || linearCoverage)
        DilateCoveredAttributes(rgba, width, height, columns, rows);
    const auto firstMip = SelectTextureResidentMip(width, height, settings.maxResidentDimension);
    const auto endMip = settings.mipmapped ? VansTextureArtifact::CountMips(width, height) : firstMip + 1;
    VansCookedTextureData encoded;
    encoded.format = format;
    encoded.mips.reserve(endMip - firstMip);
    for (std::uint32_t level = 0; level < endMip; ++level)
    {
        if (level != 0)
        {
            rgba = tangentNormal ? DownsampleTangentNormals(rgba.data(), width, height) :
                DownsampleRGBA8(rgba.data(), width, height, !settings.linear, coverageNormal, linearCoverage);
            width = std::max(1, width / 2);
            height = std::max(1, height / 2);
            if (colorCoverage && width >= columns && height >= rows)
                PreserveAlphaCoverage(rgba, width, height, columns, rows, .5f, coverage);
            if (coverageNormal || linearCoverage)
                DilateCoveredAttributes(rgba, width, height, columns, rows);
        }
        if (level < firstMip)
            continue;
        auto payload = settings.compressed ? CompressBlocks(rgba.data(), width, height, format)
                                           : PackUncompressed(rgba.data(), width, height, channels);
        const auto offset = VansTextureArtifact::AlignMipOffset(encoded.data.size());
        if (offset > VansTextureArtifact::MaxPayloadBytes ||
            payload.size() > VansTextureArtifact::MaxPayloadBytes - offset)
        {
            error = "Texture mip chain exceeds the artifact size limit";
            return false;
        }
        encoded.mips.push_back({std::uint32_t(width), std::uint32_t(height), offset, payload.size()});
        if (level == firstMip)
        {
            encoded.width = width;
            encoded.height = height;
            encoded.data = std::move(payload);
        }
        else
        {
            encoded.data.resize(static_cast<std::size_t>(offset), 0);
            encoded.data.insert(encoded.data.end(), payload.begin(), payload.end());
        }
    }
    result = std::move(encoded);
    return true;
}

std::uint64_t VansTextureCooker::InputKey(const std::filesystem::path& sourcePath,
    const VansTextureAssetImportSettings& settings, std::uint64_t sourceHash)
{
    const auto extension = LowerExtension(sourcePath);
    if (settings.precision != "low8" || (extension != L".png" && extension != L".jpg" &&
        extension != L".jpeg" && extension != L".tga"))
        return 0;
    return TextureInputKey(settings, sourceHash);
}

bool VansTextureCooker::IsArtifactCurrent(const std::filesystem::path& artifactPath, std::uint64_t inputKey)
{
    if (!inputKey)
        return false;
    VansTextureArtifact::Header header;
    std::vector<VansCookedTextureMip> mips;
    std::string error;
    VansReadFileLease file;
    return OpenCookedTexture(artifactPath, file, error) &&
        ReadHeaderAndTable(file, artifactPath, header, mips, error) &&
        header.inputKey == inputKey &&
        (header.mipCount == 1 || header.mipCount == VansTextureArtifact::CountMips(header.width, header.height));
}

VansTextureCookResult VansTextureCooker::CookIfNeeded(
    const std::filesystem::path& sourcePath,
    const VansAssetMeta& meta,
    const std::filesystem::path& artifactRoot,
    const VansFileFingerprint& source)
{
    VansTextureCookResult result;
    VansTextureAssetImportSettings settings;
    if (!ReadTextureImportSettings(meta, settings, result.error))
    {
        result.status = VansTextureCookStatus::Failed;
        return result;
    }
    const auto inputKey = InputKey(sourcePath, settings, source.contentHash);
    if (artifactRoot.empty() || !inputKey)
        return result;
    if (settings.mipmapped)
        settings.maxResidentDimension = 0;

    const auto artifact = VansDerivedArtifactLayout::ImportedRuntimeCache(
        artifactRoot, VansAssetType::Texture, meta.guid);
    if (IsArtifactCurrent(artifact.path, inputKey))
    {
        result.status = VansTextureCookStatus::UpToDate;
        result.artifactPath = artifact.path;
        return result;
    }

    VansReadFileLease sourceFile;
    if (const auto error = VansOpenRead(sourcePath, sourceFile))
    {
        result.status = VansTextureCookStatus::Failed;
        result.error = "Cannot open texture input: " + sourcePath.u8string() + " (" + error.Message() + ")";
        return result;
    }

    std::string bytes;
    if (const auto readError = VansReadAll(sourceFile, bytes, (std::numeric_limits<int>::max)()))
    {
        result.status = VansTextureCookStatus::Failed;
        result.error = "Cannot read texture: " + sourcePath.u8string() + " (" + readError.Message() + ")";
        return result;
    }
    if (ComputeMemoryFnv1a64(bytes.data(), bytes.size()) != source.contentHash)
    {
        result.status = VansTextureCookStatus::Failed;
        result.error = "Texture source changed after indexing: " + sourcePath.u8string();
        return result;
    }
    VansCookedTextureData encoded;
    if (!EncodeSource(bytes, settings, encoded, result.error))
    {
        result.status = VansTextureCookStatus::Failed;
        result.error += ": " + sourcePath.u8string();
        return result;
    }

    VansTextureArtifact::Header header;
    header.format = encoded.format;
    header.width = encoded.width;
    header.height = encoded.height;
    header.mipCount = static_cast<std::uint32_t>(encoded.mips.size());
    header.inputKey = inputKey;
    header.tableOffset = VansTextureArtifact::HeaderBytes;
    header.dataOffset = header.tableOffset + encoded.mips.size() * VansTextureArtifact::MipEntryBytes;
    header.dataSize = encoded.data.size();
    if (!PublishArtifact(artifact.path, header, encoded.mips, encoded.data, result.error))
    {
        result.status = VansTextureCookStatus::Failed;
        return result;
    }
    result.status = VansTextureCookStatus::Cooked;
    result.artifactPath = artifact.path;
    return result;
}

bool VansTextureCooker::LoadArtifact(
    const std::filesystem::path& artifactPath,
    VansCookedTextureData& result,
    std::string& error,
    std::uint32_t maxResidentDimension)
{
    VansReadFileLease file;
    return OpenCookedTexture(artifactPath, file, error) &&
        LoadArtifact(file, artifactPath, result, error, maxResidentDimension);
}

bool VansTextureCooker::LoadArtifact(
    const VansReadFileLease& file,
    const std::filesystem::path& artifactPath,
    VansCookedTextureData& result,
    std::string& error,
    std::uint32_t maxResidentDimension)
{
    VansTextureArtifact::Header header;
    std::vector<VansCookedTextureMip> artifactMips;
    if (!ReadHeaderAndTable(file, artifactPath, header, artifactMips, error))
        return false;

    VansCookedTextureData loaded;
    loaded.format = header.format;
    const std::size_t firstMip = SelectTextureResidentMip(
        header.width, header.height, maxResidentDimension);
    if (firstMip >= artifactMips.size())
    {
        error = "Cooked texture mip selection exceeds table: " + artifactPath.string();
        return false;
    }
    const std::uint64_t firstOffset = artifactMips[firstMip].offset;
    loaded.width = artifactMips[firstMip].width;
    loaded.height = artifactMips[firstMip].height;
    loaded.data.resize(static_cast<std::size_t>(header.dataSize - firstOffset));
    if (!VansFileStorage::ReadByteRange(file, artifactPath, header.dataOffset + firstOffset,
        loaded.data.data(), loaded.data.size(), error))
        return false;
    loaded.mips.reserve(artifactMips.size() - firstMip);
    for (std::size_t index = firstMip; index < artifactMips.size(); ++index)
    {
        const VansCookedTextureMip& mip = artifactMips[index];
        loaded.mips.push_back({ mip.width, mip.height, mip.offset - firstOffset, mip.size });
    }

    result = std::move(loaded);
    return true;
}
}
