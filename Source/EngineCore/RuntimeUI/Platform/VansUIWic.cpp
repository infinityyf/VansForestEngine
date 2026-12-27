#include "VansUIWic.h"
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace VansRuntime
{
    VansUITexturePtr DecodeVansUIImage(const void* data,size_t size, uint32_t targetWidth, uint32_t targetHeight)
    {
        using Microsoft::WRL::ComPtr;
        if (!data || !size || size>UINT32_MAX) return {};
        struct VansUIApartment
        {
            HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            ~VansUIApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
        } apartment;
        if (FAILED(apartment.result) && apartment.result!=RPC_E_CHANGED_MODE) return {};
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        UINT w=0,h=0;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(const_cast<void*>(data)),DWORD(size))) ||
            FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder)) ||
            FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&w,&h)) ||
            !w || !h || w>16384 || h>16384 || size_t(w)*h>64*1024*1024 ||
            FAILED(factory->CreateFormatConverter(&converter))) return {};
        // Filter high density art once, before it enters the per-slot GPU atlas.
        IWICBitmapSource* source=frame.Get();
        ComPtr<IWICBitmapScaler> scaler;
        if (targetWidth && targetHeight && targetWidth<=w && targetHeight<=h && (targetWidth<w || targetHeight<h))
        {
            if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(source,targetWidth,targetHeight,WICBitmapInterpolationModeFant))) return {};
            w=targetWidth; h=targetHeight; source=scaler.Get();
        }
        // A scaler may produce BGRA/PBGRA even for an RGBA source.
        if (FAILED(converter->Initialize(source,GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
            nullptr,0,WICBitmapPaletteTypeCustom))) return {};
        auto image=std::make_shared<VansUITexture>();
        image->width=w;
        image->height=h;
        image->channels=4;
        image->srgb=targetWidth && targetHeight;
        image->pixels.resize(size_t(w)*h*4);
        if (FAILED(converter->CopyPixels(nullptr,w*4,w*h*4,image->pixels.data()))) return {};
        return image;
    }
}
