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
#include <optional>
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

struct CookSettings
{
    VansCookedTextureFormat format;
    int channels;
    std::string mipFilter;
    int atlasColumns;
    int atlasRows;
    bool srgbColor;

    std::uint64_t InputKey(std::uint64_t sourceHash) const
    {
        auto hash = ContinueUint64LittleEndianFnv1a64(sourceHash, static_cast<std::uint64_t>(format));
        // 通道选择参与失效键，同时使旧固定 BC3 策略产物按当前数据驱动策略重建。
        hash = ContinueUint64LittleEndianFnv1a64(hash, static_cast<std::uint64_t>(channels));
        hash = ContinueUint64LittleEndianFnv1a64(hash, srgbColor?1u:0u);
        hash = ContinueMemoryFnv1a64(hash, mipFilter.data(), mipFilter.size());
        hash = ContinueUint64LittleEndianFnv1a64(hash, static_cast<std::uint64_t>(atlasColumns));
        hash = ContinueUint64LittleEndianFnv1a64(hash, static_cast<std::uint64_t>(atlasRows));
        return hash ? hash : 1;
    }
};

std::optional<CookSettings> ReadCookSettings(const std::filesystem::path& sourcePath, const VansAssetMeta& meta)
{
    const auto extension = LowerExtension(sourcePath);
    if (extension != L".png" && extension != L".jpg" && extension != L".jpeg" && extension != L".tga")
        return std::nullopt;
    const auto precision = meta.ReadStringSetting("precision", "low8");
    if (precision != "low8" && precision != "8" && precision != "rgba8")
        return std::nullopt;

    const int channels = meta.ReadIntSetting("importChannel", 4);
    const bool compress = meta.ReadBoolSetting("useCompress", true);
    if (channels < 1 || channels > 4 || (!compress && channels == 3))
        return std::nullopt;
    if (compress && channels <= 2 && meta.ReadStringSetting("colorSpace", "sRGB") != "linear")
        return std::nullopt;
    const auto format = compress ? (channels == 1 ? VansCookedTextureFormat::BC4 :
        channels == 2 ? VansCookedTextureFormat::BC5 : channels == 3 ? VansCookedTextureFormat::BC1 : VansCookedTextureFormat::BC3) :
        channels == 1 ? VansCookedTextureFormat::R8 :
        channels == 2 ? VansCookedTextureFormat::RG8 : VansCookedTextureFormat::RGBA8;
    return CookSettings{format, channels, meta.ReadStringSetting("mipFilter", "box"),
        meta.ReadIntSetting("mipAtlasColumns", 1), meta.ReadIntSetting("mipAtlasRows", 1),
        meta.ReadStringSetting("colorSpace", "sRGB")=="sRGB"};
}

// 原始覆盖率保持不变；每级 mip 的双线性 footprint 都有相邻表面属性，且不越过图集 tile。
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

std::vector<std::uint8_t> DownsampleRGBA8(const std::uint8_t* source, int width, int height,
    bool srgbColor,bool objectNormal,bool linearCoverage)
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
            for (int channel = 0; channel < 4; ++channel)
            {
                if(srgbColor && channel<3) {
                    const auto linear=[](float c){c/=255.f;return c<=.04045f?c/12.92f:std::pow((c+.055f)/1.055f,2.4f);};
                    const float c=(linear(p00[channel])+linear(p10[channel])+linear(p01[channel])+linear(p11[channel]))*.25f;
                    const float encoded=c<=.0031308f?c*12.92f:1.055f*std::pow(c,1.f/2.4f)-.055f;
                    output[channel]=static_cast<uint8_t>(std::lround(std::clamp(encoded,0.f,1.f)*255.f));
                } else output[channel] = static_cast<std::uint8_t>(
                    (static_cast<unsigned>(p00[channel]) + p10[channel] + p01[channel] + p11[channel]) >> 2);
            }
            if(objectNormal||linearCoverage) {
                const std::uint8_t* samples[]={p00,p10,p01,p11};
                const float weight=float(p00[3])+p10[3]+p01[3]+p11[3];
                glm::vec3 value(0);
                for(const auto* pixel:samples) {
                    const glm::vec3 v(pixel[0]/255.f,pixel[1]/255.f,pixel[2]/255.f);
                    value+=(objectNormal?v*2.f-1.f:v)*float(pixel[3]);
                }
                if(weight>0)value/=weight;
                else value=objectNormal?glm::vec3(0,0,1):glm::vec3(1);
                if(objectNormal) value=glm::dot(value,value)>1.e-10f?glm::normalize(value):glm::vec3(0,0,1);
                if(objectNormal)value=value*.5f+.5f;
                for(int channel=0;channel<3;++channel)
                    output[channel]=static_cast<uint8_t>(std::lround(std::clamp(value[channel],0.f,1.f)*255.f));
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
    std::vector<std::uint8_t> result(pixelCount * static_cast<std::size_t>(channelCount));
    for (std::size_t pixel = 0; pixel < pixelCount; ++pixel)
    {
        for (int channel = 0; channel < channelCount; ++channel)
            result[pixel * channelCount + channel] = source[pixel * 4u + channel];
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

std::uint64_t VansTextureCooker::InputKey(
    const std::filesystem::path& sourcePath, const VansAssetMeta& meta, std::uint64_t sourceHash)
{
    const auto settings = ReadCookSettings(sourcePath, meta);
    return settings ? settings->InputKey(sourceHash) : 0;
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
        header.mipCount == VansTextureArtifact::CountMips(header.width, header.height);
}

VansTextureCookResult VansTextureCooker::CookIfNeeded(
    const std::filesystem::path& sourcePath,
    const VansAssetMeta& meta,
    const std::filesystem::path& artifactRoot,
    const VansFileFingerprint& source)
{
    VansTextureCookResult result;
    const auto settings = ReadCookSettings(sourcePath, meta);
    if (artifactRoot.empty() || !settings)
        return result;

    const auto artifact = VansDerivedArtifactLayout::ImportedRuntimeCache(
        artifactRoot, VansAssetType::Texture, meta.guid);
    const auto inputKey = settings->InputKey(source.contentHash);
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

    int width = 0;
    int height = 0;
    int sourceChannels = 0;
    stbi_uc* loaded = nullptr;
    {
        std::string bytes;
        if (const auto readError = VansReadAll(sourceFile, bytes, (std::numeric_limits<int>::max)()))
        {
            result.status = VansTextureCookStatus::Failed;
            result.error = "Cannot read texture for offline cooking: " + sourcePath.string() +
                " (" + readError.Message() + ")";
            return result;
        }
        if (ComputeMemoryFnv1a64(bytes.data(), bytes.size()) != source.contentHash)
        {
            result.status = VansTextureCookStatus::Failed;
            result.error = "Texture source changed after indexing: " + sourcePath.u8string();
            return result;
        }
        loaded = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()),
            &width, &height, &sourceChannels, 4);
    }
    if (!loaded || width <= 0 || height <= 0)
    {
        result.status = VansTextureCookStatus::Failed;
        result.error = "Cannot decode texture for offline cooking: " + sourcePath.string();
        if (loaded)
            stbi_image_free(loaded);
        return result;
    }

    const std::size_t baseBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (baseBytes > VansTextureArtifact::MaxPayloadBytes)
    {
        stbi_image_free(loaded);
        result.status = VansTextureCookStatus::Failed;
        result.error = "Texture is too large for the offline cooker: " + sourcePath.string();
        return result;
    }

    std::vector<std::uint8_t> rgba(loaded, loaded + baseBytes);
    stbi_image_free(loaded);
    const auto& mipFilter = settings->mipFilter;
    const bool colorCoverage=mipFilter=="colorCoverage",objectNormal=mipFilter=="normalCoverage",linearCoverage=mipFilter=="attributeCoverage";
    const int atlasColumns = settings->atlasColumns;
    const int atlasRows = settings->atlasRows;
    auto outputFormat=settings->format;
    const bool useCompress=outputFormat==VansCookedTextureFormat::BC1||outputFormat==VansCookedTextureFormat::BC3||
        outputFormat==VansCookedTextureFormat::BC4||outputFormat==VansCookedTextureFormat::BC5;
    if((mipFilter!="box"&&!colorCoverage&&!objectNormal&&!linearCoverage)||atlasColumns<1||atlasRows<1||
        width%atlasColumns||height%atlasRows) {
        result.status=VansTextureCookStatus::Failed;result.error="Invalid texture mip filter or atlas layout: "+sourcePath.string();return result;
    }
    const auto coverage=colorCoverage?AlphaCoverage(rgba,width,height,atlasColumns,atlasRows,.5f):std::vector<float>{};
    if(objectNormal||linearCoverage)DilateCoveredAttributes(rgba,width,height,atlasColumns,atlasRows);
    // 没有覆盖率语义且整张 A=1 时，BC1 的 RGB 与 BC3 使用同一个颜色编码器；不丢失有效 alpha。
    if(outputFormat==VansCookedTextureFormat::BC3&&!colorCoverage&&!linearCoverage)
    {
        bool opaque=true;for(std::size_t i=3;i<rgba.size();i+=4)if(rgba[i]!=255){opaque=false;break;}
        if(opaque)outputFormat=VansCookedTextureFormat::BC1;
    }

    const auto mipCount = VansTextureArtifact::CountMips(width, height);
    std::vector<VansCookedTextureMip> artifactMips;
    artifactMips.reserve(static_cast<std::size_t>(mipCount));
    std::vector<std::uint8_t> artifactData;
    artifactData.reserve(useCompress ? baseBytes / 3u + 256u : baseBytes);

    int mipWidth = width;
    int mipHeight = height;
    for (std::uint32_t mipIndex = 0; mipIndex < mipCount; ++mipIndex)
    {
        std::vector<std::uint8_t> mipPayload = useCompress
            ? CompressBlocks(rgba.data(), mipWidth, mipHeight, outputFormat)
            : PackUncompressed(rgba.data(), mipWidth, mipHeight, settings->channels);
        const std::size_t alignedOffset = static_cast<std::size_t>(
            VansTextureArtifact::AlignMipOffset(artifactData.size()));
        if (alignedOffset > VansTextureArtifact::MaxPayloadBytes ||
            mipPayload.size() > VansTextureArtifact::MaxPayloadBytes - alignedOffset)
        {
            result.status = VansTextureCookStatus::Failed;
            result.error = "Cooked texture mip chain exceeds the artifact size limit: " + sourcePath.string();
            return result;
        }
		artifactData.resize(alignedOffset, 0u);
        VansCookedTextureMip mip;
        mip.width = static_cast<std::uint32_t>(mipWidth);
        mip.height = static_cast<std::uint32_t>(mipHeight);
        mip.offset = static_cast<std::uint64_t>(artifactData.size());
        mip.size = static_cast<std::uint64_t>(mipPayload.size());
        artifactMips.push_back(mip);
        artifactData.insert(artifactData.end(), mipPayload.begin(), mipPayload.end());

        if (mipIndex + 1 < mipCount)
        {
            rgba = DownsampleRGBA8(rgba.data(), mipWidth, mipHeight,settings->srgbColor,objectNormal,linearCoverage);
            mipWidth = std::max(1, mipWidth / 2);
            mipHeight = std::max(1, mipHeight / 2);
            if(colorCoverage && mipWidth>=atlasColumns && mipHeight>=atlasRows)
                PreserveAlphaCoverage(rgba,mipWidth,mipHeight,atlasColumns,atlasRows,.5f,coverage);
            if(objectNormal||linearCoverage)DilateCoveredAttributes(rgba,mipWidth,mipHeight,atlasColumns,atlasRows);
        }
    }

    VansTextureArtifact::Header header;
    header.format = outputFormat;
    header.width = static_cast<std::uint32_t>(width);
    header.height = static_cast<std::uint32_t>(height);
    header.mipCount = static_cast<std::uint32_t>(artifactMips.size());
    header.inputKey = inputKey;
    header.tableOffset = VansTextureArtifact::HeaderBytes;
    header.dataOffset = header.tableOffset + artifactMips.size() * VansTextureArtifact::MipEntryBytes;
    header.dataSize = artifactData.size();

    if (!PublishArtifact(artifact.path, header, artifactMips, artifactData, result.error))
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
