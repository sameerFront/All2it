// Pictures through the Windows Imaging Component, which also knows HEIC, AVIF and camera formats when their codecs are installed.
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>

#include "content/extractors.h"

namespace a2::extract {
using Microsoft::WRL::ComPtr;
using worker::Status;

Picture decodePicture(const QString& path, int maxW, int maxH) {
    Picture p;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr)) hr = wic->CreateDecoderFromFilename(reinterpret_cast<const wchar_t*>(path.utf16()), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &frame);
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0) { p.status = hr == WINCODEC_ERR_COMPONENTNOTFOUND ? Status::Unsupported : Status::Unreadable; return p; }
    if (std::uint64_t{w} * h > 400'000'000ULL) { p.status = Status::TooLarge; return p; }

    ComPtr<IWICBitmapSource> src = frame;
    const double k = std::min({1.0, double(maxW) / w, double(maxH) / h});
    ComPtr<IWICBitmapScaler> scaler;
    if (k < 1.0 && SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(src.Get(), std::max(1u, UINT(w * k)), std::max(1u, UINT(h * k)), WICBitmapInterpolationModeFant))) src = scaler;
    ComPtr<IWICFormatConverter> conv;
    hr = wic->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    src = conv;
    // Photos store their rotation separately (EXIF orientation).
    ComPtr<IWICMetadataQueryReader> meta;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(hr) && SUCCEEDED(frame->GetMetadataQueryReader(&meta)) && SUCCEEDED(meta->GetMetadataByName(L"System.Photo.Orientation", &v)) && v.vt == VT_UI2) {
        const WICBitmapTransformOptions turn = v.uiVal == 3 ? WICBitmapTransformRotate180 : v.uiVal == 6 ? WICBitmapTransformRotate90 : v.uiVal == 8 ? WICBitmapTransformRotate270 : WICBitmapTransformRotate0;
        ComPtr<IWICBitmap> held;  // rotating needs random access
        ComPtr<IWICBitmapFlipRotator> rot;
        if (turn != WICBitmapTransformRotate0 && SUCCEEDED(wic->CreateBitmapFromSource(src.Get(), WICBitmapCacheOnLoad, &held)) && SUCCEEDED(wic->CreateBitmapFlipRotator(&rot)) && SUCCEEDED(rot->Initialize(held.Get(), turn))) src = rot;
    }
    PropVariantClear(&v);
    UINT ow = 0, oh = 0;
    if (SUCCEEDED(hr)) hr = src->GetSize(&ow, &oh);
    if (SUCCEEDED(hr)) {
        p.pixels.resize(qsizetype{ow} * oh * 4);
        hr = src->CopyPixels(nullptr, ow * 4, static_cast<UINT>(p.pixels.size()), reinterpret_cast<BYTE*>(p.pixels.data()));
    }
    if (FAILED(hr)) { p.status = Status::Unreadable; p.pixels.clear(); return p; }
    p.width = static_cast<int>(ow);
    p.height = static_cast<int>(oh);
    p.pages = 1;
    return p;
}

}  // namespace a2::extract
