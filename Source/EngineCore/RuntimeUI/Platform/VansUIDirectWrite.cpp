#include "../Core/VansUIText.h"
#include "../Format/VansUIValues.h"

#include <windows.h>
#include <dwrite_3.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <unordered_map>

namespace VansRuntime
{
    namespace
    {
        using namespace Microsoft::WRL;
        std::wstring Wide(std::string_view s)
        {
            if (s.empty() || s.size()>16*1024*1024) return {};
            int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
            if (size<=0) return {};
            std::wstring result(size,L'\0');
            MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),result.data(),size);
            return result;
        }

        struct VansUIGlyphKey
        {
            IDWriteFontFace* face;
            UINT16 glyph;
            float size;
            bool operator==(const VansUIGlyphKey& other) const
            {
                return face==other.face && glyph==other.glyph && size==other.size;
            }
        };

        struct VansUIGlyphHash
        {
            size_t operator()(VansUIGlyphKey key) const
            {
                return (size_t(key.face)>>4) ^ (size_t(key.glyph)*2654435761u) ^ std::hash<float>{}(key.size);
            }
        };

        struct VansUICachedGlyph
        {
            ComPtr<IDWriteFontFace> face;
            VansUITexturePtr texture;
            float x=0,y=0;
            std::uint64_t lastUse=0;
        };

        // DirectWrite 负责分簇、回退、字形定位和灰度栅格。缓存与四边形生成由引擎持有。
        class VansUIGlyphRenderer final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,IDWriteTextRenderer>
        {
        public:
            ComPtr<IDWriteFactory2> factory;
            std::unordered_map<VansUIGlyphKey,VansUICachedGlyph,VansUIGlyphHash> cache;
            size_t bytes=0;
            std::uint64_t serial=0;
            float scale=1;
            VansUITextLayout* output=nullptr;

            HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*,BOOL* disabled) override
            { *disabled=TRUE; return S_OK; }
            HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*,DWRITE_MATRIX* matrix) override
            { *matrix={1,0,0,1,0,0}; return S_OK; }
            HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*,FLOAT* value) override
            { *value=scale; return S_OK; }
            HRESULT STDMETHODCALLTYPE DrawUnderline(void*,FLOAT,FLOAT,const DWRITE_UNDERLINE*,IUnknown*) override
            { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*,FLOAT,FLOAT,const DWRITE_STRIKETHROUGH*,IUnknown*) override
            { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE DrawInlineObject(void*,FLOAT,FLOAT,IDWriteInlineObject*,BOOL,BOOL,IUnknown*) override
            { return E_NOTIMPL; }

            bool Raster(VansUIGlyphKey key,VansUICachedGlyph& tile)
            {
                const float advance=0;
                DWRITE_GLYPH_OFFSET offset{};
                DWRITE_GLYPH_RUN run{key.face,key.size,1,&key.glyph,&advance,&offset,FALSE,0};
                ComPtr<IDWriteGlyphRunAnalysis> analysis;
                if (FAILED(factory->CreateGlyphRunAnalysis(&run,nullptr,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                    DWRITE_MEASURING_MODE_NATURAL,DWRITE_GRID_FIT_MODE_DISABLED,DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
                    0,0,&analysis))) return false;
                RECT rect{};
                if (FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1,&rect))) return false;
                const int w=rect.right-rect.left, h=rect.bottom-rect.top;
                tile.face=key.face;
                if (w<=0 || h<=0) return true;
                if (w>2048 || h>2048) return false;
                auto mask=std::make_shared<VansUITexture>();
                mask->width=w;
                mask->height=h;
                mask->pixels.resize(size_t(w)*h);
                if (FAILED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1,&rect,mask->pixels.data(),w*h)))
                    return false;
                tile.x=float(rect.left);
                tile.y=float(rect.top);
                tile.texture=std::move(mask);
                bytes+=size_t(w)*h;
                return true;
            }

            HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*,FLOAT x,FLOAT y,DWRITE_MEASURING_MODE,
                const DWRITE_GLYPH_RUN* run,const DWRITE_GLYPH_RUN_DESCRIPTION*,IUnknown*) override
            {
                const bool rtl=(run->bidiLevel&1)!=0;
                for (UINT32 i=0;i<run->glyphCount;++i)
                {
                    VansUIGlyphKey key{run->fontFace,run->glyphIndices[i],run->fontEmSize*scale};
                    auto [it,inserted]=cache.try_emplace(key);
                    auto& tile=it->second;
                    if (inserted && !Raster(key,tile)) { cache.erase(it); return E_FAIL; }
                    tile.lastUse=serial;
                    if (rtl) x-=run->glyphAdvances[i];
                    auto offset=run->glyphOffsets ? run->glyphOffsets[i] : DWRITE_GLYPH_OFFSET{};
                    if (tile.texture)
                    {
                        auto tx=std::round((x+(rtl?-1.f:1.f)*offset.advanceOffset)*scale);
                        auto ty=std::round((y-offset.ascenderOffset)*scale);
                        output->glyphs.push_back({tile.texture,{(tx+tile.x)/scale,(ty+tile.y)/scale,
                            tile.texture->width/scale,tile.texture->height/scale}});
                    }
                    if (!rtl) x+=run->glyphAdvances[i];
                }
                return S_OK;
            }

            void TrimCache()
            {
                if (bytes<=8*1024*1024 && cache.size()<16384) return;
                for (auto it=cache.begin();it!=cache.end();)
                {
                    if (it->second.lastUse+16>=serial) { ++it; continue; }
                    if (it->second.texture) bytes-=it->second.texture->pixels.size();
                    it=cache.erase(it);
                }
            }
        };

        class VansUIDirectWrite final : public VansUITextService
        {
            ComPtr<IDWriteFactory2> factory;
            ComPtr<IDWriteInMemoryFontFileLoader> loader;
            ComPtr<IDWriteFontCollection1> custom;
            ComPtr<IDWriteFontCollection> system;
            ComPtr<VansUIGlyphRenderer> renderer;

            // 同一字体集合内复用短标签，按文本散列分组，四路轮换。编辑内容不进入共享缓存。
            struct VansUIShapeEntry
            {
                VansUIFont font;
                std::string text;
                float width=0,scale=0;
                std::shared_ptr<const VansUITextLayout> layout;

                bool Matches(const VansUIFont& f,const std::string& value,float w,float s) const
                {
                    return layout && width==w && scale==s && text==value &&
                        font.size==f.size && font.weight==f.weight && font.wrap==f.wrap &&
                        font.lineHeight==f.lineHeight && font.alignment==f.alignment && font.family==f.family;
                }
            };
            struct VansUIShapeGroup
            {
                VansUIShapeEntry entries[4];
                unsigned next=0;
            };
            VansUIShapeGroup groups[64];

            bool Family(std::wstring_view name,IDWriteFontCollection* collection)
            {
                UINT32 index;
                BOOL found=FALSE;
                return collection && SUCCEEDED(collection->FindFamilyName(name.data(),&index,&found)) && found;
            }

            void Carets(IDWriteTextLayout* layout,const std::wstring& text,VansUITextLayout& result)
            {
                UINT32 count=0;
                layout->GetClusterMetrics(nullptr,0,&count);
                std::vector<DWRITE_CLUSTER_METRICS> clusters(count);
                if (count && FAILED(layout->GetClusterMetrics(clusters.data(),count,&count))) return;
                size_t offset=0;
                UINT32 pos=0;
                for (UINT32 i=0;i<=count;++i)
                {
                    FLOAT x=0,y=0;
                    DWRITE_HIT_TEST_METRICS metrics{};
                    if (SUCCEEDED(layout->HitTestTextPosition(pos,FALSE,&x,&y,&metrics)))
                        result.stops.push_back({offset,x,y,metrics.height});
                    if (i==count) break;
                    auto length=clusters[i].length;
                    offset+=WideCharToMultiByte(CP_UTF8,0,text.data()+pos,length,nullptr,0,nullptr,nullptr);
                    pos+=length;
                }
            }
        public:
            bool Init(const std::vector<std::shared_ptr<const std::vector<std::uint8_t>>>& fonts)
            {
                if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory2),
                    reinterpret_cast<IUnknown**>(factory.GetAddressOf()))) ||
                    FAILED(factory->GetSystemFontCollection(&system))) return false;
                renderer=Make<VansUIGlyphRenderer>();
                renderer->factory=factory;
                if (fonts.empty()) return true;
                ComPtr<IDWriteFactory5> f5;
                ComPtr<IDWriteFontSetBuilder1> builder;
                if (FAILED(factory.As(&f5)) || FAILED(f5->CreateFontSetBuilder(&builder)) ||
                    FAILED(f5->CreateInMemoryFontFileLoader(&loader)) ||
                    FAILED(factory->RegisterFontFileLoader(loader.Get()))) return false;
                for (const auto& bytes : fonts)
                {
                    ComPtr<IDWriteFontFile> file;
                    if (!bytes || bytes->empty() || bytes->size()>UINT32_MAX ||
                        FAILED(loader->CreateInMemoryFontFileReference(factory.Get(),bytes->data(),
                            UINT32(bytes->size()),nullptr,&file)) || FAILED(builder->AddFontFile(file.Get()))) return false;
                }
                ComPtr<IDWriteFontSet> set;
                return SUCCEEDED(builder->CreateFontSet(&set)) && SUCCEEDED(f5->CreateFontCollectionFromFontSet(set.Get(),&custom));
            }

            ~VansUIDirectWrite() override
            {
                renderer.Reset();
                custom.Reset();
                if (loader) factory->UnregisterFontFileLoader(loader.Get());
            }

            std::shared_ptr<const VansUITextLayout> Shape(const VansUIFont& font,const std::string& text,
                float maxWidth,float scale,bool editable) override
            {
                VansUIShapeGroup* group=nullptr;
                if (!editable && !text.empty() && text.size()<=128 && font.family.size()<=256 && font.size*scale<=64)
                {
                    group=&groups[std::hash<std::string>{}(text)%64];
                    for (const auto& entry:group->entries)
                        if (entry.Matches(font,text,maxWidth,scale)) return entry.layout;
                }
                auto result=std::make_shared<VansUITextLayout>();
                if (text.empty() && !editable) return result;
                std::wstring value=Wide(text), family=L"Segoe UI";
                IDWriteFontCollection* collection=system.Get();
                std::wstring cjk;
                auto names=std::string_view(font.family);
                while (!names.empty())
                {
                    auto split=names.find(',');
                    auto token=VansUIValues::Trim(names.substr(0,split));
                    auto hash=token.rfind('#');
                    std::wstring candidate=Wide(token.substr(hash==token.npos ? 0 : hash+1));
                    auto* match=Family(candidate,custom.Get()) ? static_cast<IDWriteFontCollection*>(custom.Get()) :
                        Family(candidate,system.Get()) ? system.Get() : nullptr;
                    if (match)
                    {
                        family=std::move(candidate);
                        collection=match;
                        if (split!=names.npos)
                        {
                            auto tail=VansUIValues::Trim(names.substr(split+1));
                            auto marker=tail.rfind('#');
                            if (marker!=tail.npos) cjk=Wide(tail.substr(marker+1));
                        }
                        break;
                    }
                    if (split==names.npos) break;
                    names.remove_prefix(split+1);
                }
                ComPtr<IDWriteTextFormat> format;
                const float size=std::clamp(font.size,1.f,1024.f);
                if (FAILED(factory->CreateTextFormat(family.c_str(),collection,DWRITE_FONT_WEIGHT(font.weight),
                    DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"zh-CN",&format))) return {};
                format->SetWordWrapping(font.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
                if (font.lineHeight>0)
                    format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,font.lineHeight,
                        (font.lineHeight-size)*.5f+size*.85f);
                ComPtr<IDWriteTextLayout> layout;
                if (FAILED(factory->CreateTextLayout(value.data(),UINT32(value.size()),format.Get(),maxWidth,1e7f,&layout))) return {};
                if (!cjk.empty() && Family(cjk,custom.Get()))
                {
                    for (UINT32 i=0;i<value.size();)
                    {
                        if (value[i]<0x2e80) { ++i; continue; }
                        UINT32 start=i;
                        while (i<value.size() && value[i]>=0x2e80) ++i;
                        layout->SetFontCollection(custom.Get(),{start,i-start});
                        layout->SetFontFamilyName(cjk.c_str(),{start,i-start});
                    }
                }
                DWRITE_TEXT_METRICS metrics{};
                if (FAILED(layout->GetMetrics(&metrics))) return {};
                result->size={metrics.widthIncludingTrailingWhitespace,metrics.height};
                if (font.alignment>0 && maxWidth<1e7f)
                    layout->SetTextAlignment(font.alignment==1 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
                if (editable) Carets(layout.Get(),value,*result);
                renderer->scale=scale;
                renderer->output=result.get();
                ++renderer->serial;
                const auto hr=layout->Draw(nullptr,renderer.Get(),0,0);
                renderer->output=nullptr;
                renderer->TrimCache();
                if (FAILED(hr)) return {};
                if (group && result->glyphs.size()<=64)
                    group->entries[group->next++%4]={font,text,maxWidth,scale,result};
                return result;
            }
        };
    }

    std::shared_ptr<VansUITextService> CreateVansUITextService(
        const std::vector<std::shared_ptr<const std::vector<std::uint8_t>>>& fonts)
    {
        auto service=std::make_shared<VansUIDirectWrite>();
        if (!service->Init(fonts)) return {};
        return service;
    }
}
