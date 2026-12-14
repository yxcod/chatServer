#include "ImageThumbnail.h"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#elif defined(__APPLE__)
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#endif

namespace api::thumbnail {
namespace {
constexpr unsigned maxSide = 448;
constexpr unsigned targetBytes = 80 * 1024;
bool validSize(unsigned width, unsigned height) {
    return width && height && width <= 32768 && height <= 32768 &&
        std::uint64_t(width) * height <= 50000000;
}

#if defined(_WIN32)
using Microsoft::WRL::ComPtr;

WICBitmapTransformOptions orientation(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> metadata;
    if (FAILED(frame->GetMetadataQueryReader(&metadata))) return WICBitmapTransformRotate0;
    PROPVARIANT value{};
    unsigned tag = 1;
    if (SUCCEEDED(metadata->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)) &&
        value.vt == VT_UI2) tag = value.uiVal;
    PropVariantClear(&value);
    // WIC rotates clockwise before applying the flip.
    const unsigned transforms[] = {0, 0, WICBitmapTransformFlipHorizontal,
        WICBitmapTransformRotate180, WICBitmapTransformFlipVertical,
        WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal,
        WICBitmapTransformRotate90,
        WICBitmapTransformRotate90 | WICBitmapTransformFlipVertical,
        WICBitmapTransformRotate270};
    return static_cast<WICBitmapTransformOptions>(tag <= 8 ? transforms[tag] : 0);
}

std::string encode(IWICImagingFactory* factory, unsigned w, unsigned h,
                   BYTE* bgr, float quality) {
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, &options))) return {};
    wchar_t name[] = L"ImageQuality";
    PROPBAG2 option{};
    option.pstrName = name;
    VARIANT value{};
    value.vt = VT_R4;
    value.fltVal = quality;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (FAILED(options->Write(1, &option, &value)) ||
        FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(w, h)) ||
        FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat24bppBGR ||
        FAILED(frame->WritePixels(h, w*3, w*h*3, bgr)) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};
    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > 1024*1024 ||
        FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr))) return {};
    std::string bytes(stat.cbSize.LowPart, '\0');
    ULONG read = 0;
    if (FAILED(stream->Read(bytes.data(), stat.cbSize.LowPart, &read)) || read != bytes.size()) return {};
    return bytes;
}

std::string render(const std::filesystem::path& path) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) return {};
    struct Apartment {
        bool owned;
        ~Apartment() { if (owned) CoUninitialize(); }
    } apartment{SUCCEEDED(init)};
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                  WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        !validSize(width, height)) return {};
    const auto divisor = (std::max)({maxSide, width, height});
    const auto scale = [divisor](unsigned n) {return (std::max)(1u, (n*maxSide+divisor/2)/divisor);};
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), scale(width), scale(height),
                                  WICBitmapInterpolationModeFant))) return {};
    ComPtr<IWICBitmapFlipRotator> rotator;
    IWICBitmapSource* source = scaler.Get();
    const auto transform = orientation(frame.Get());
    if (transform != WICBitmapTransformRotate0) {
        if (FAILED(factory->CreateBitmapFlipRotator(&rotator)) ||
            FAILED(rotator->Initialize(source, transform))) return {};
        source = rotator.Get();
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                   WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(converter->GetSize(&width,&height)) ||
        !width || !height || width > maxSide || height > maxSide) return {};
    const unsigned pixels = width * height;
    std::vector<BYTE> data(pixels*4);
    if (FAILED(converter->CopyPixels(nullptr, width*4, pixels*4, data.data()))) return {};
    // Composite premultiplied alpha onto white before encoding a JPEG.
    for (unsigned i=0; i<pixels; ++i) {
        const auto white = 255-data[4*i+3];
        for (unsigned c=0; c<3; ++c) data[3*i+c] = static_cast<BYTE>(white+data[4*i+c]);
    }
    auto out = encode(factory.Get(), width, height, data.data(), 0.72f);
    if (out.size()>targetBytes) out = encode(factory.Get(), width, height, data.data(), 0.48f);
    return out;
}
#elif defined(__APPLE__)
// Native ImageIO for local builds and regression tests.
template<class T> struct ScopedCF {
    T ref;
    ~ScopedCF() { if (ref) CFRelease(ref); }
};
std::string render(const std::filesystem::path& path) {
    ScopedCF<CFURLRef> url{CFURLCreateFromFileSystemRepresentation(nullptr,
        reinterpret_cast<const UInt8*>(path.c_str()), path.native().size(), false)};
    if (!url.ref) return {};
    ScopedCF<CGImageSourceRef> source{CGImageSourceCreateWithURL(url.ref, nullptr)};
    if (!source.ref) return {};
    ScopedCF<CFDictionaryRef> info{CGImageSourceCopyPropertiesAtIndex(source.ref, 0, nullptr)};
    if (!info.ref) return {};
    auto dimension = [&](CFStringRef key) {
        auto number = static_cast<CFNumberRef>(CFDictionaryGetValue(info.ref, key));
        int n = 0;
        if (number) CFNumberGetValue(number, kCFNumberIntType, &n);
        return n;
    };
    if (!validSize(dimension(kCGImagePropertyPixelWidth),dimension(kCGImagePropertyPixelHeight))) return {};
    const int side = maxSide;
    ScopedCF<CFNumberRef> size{CFNumberCreate(nullptr,kCFNumberIntType,&side)};
    const void* keys[] = {kCGImageSourceCreateThumbnailFromImageAlways,
        kCGImageSourceCreateThumbnailWithTransform,kCGImageSourceThumbnailMaxPixelSize};
    const void* values[] = {kCFBooleanTrue,kCFBooleanTrue,size.ref};
    ScopedCF<CFDictionaryRef> opts{CFDictionaryCreate(nullptr,keys,values,3,nullptr,nullptr)};
    ScopedCF<CGImageRef> image{CGImageSourceCreateThumbnailAtIndex(source.ref,0,opts.ref)};
    if (!image.ref) return {};
    for (double quality : {0.72,0.48}) {
        ScopedCF<CFMutableDataRef> data{CFDataCreateMutable(nullptr,0)};
        ScopedCF<CGImageDestinationRef> dest{CGImageDestinationCreateWithData(data.ref,CFSTR("public.jpeg"),1,nullptr)};
        if (!dest.ref) return {};
        ScopedCF<CFNumberRef> q{CFNumberCreate(nullptr,kCFNumberDoubleType,&quality)};
        const void* key = kCGImageDestinationLossyCompressionQuality;
        const void* val = q.ref;
        ScopedCF<CFDictionaryRef> settings{CFDictionaryCreate(nullptr,&key,&val,1,nullptr,nullptr)};
        CGImageDestinationAddImage(dest.ref,image.ref,settings.ref);
        if (!CGImageDestinationFinalize(dest.ref)) return {};
        const auto length = CFDataGetLength(data.ref);
        if (length<=targetBytes || quality<0.5)
            return {reinterpret_cast<const char*>(CFDataGetBytePtr(data.ref)),static_cast<size_t>(length)};
    }
    return {};
}
#else
std::string render(const std::filesystem::path&) { return {}; }
#endif
}

std::string jpeg(const std::filesystem::path& path, const std::string& sourceEtag,
                 bool privacy) {
    // One worker owns this bounded cache. Never write derivatives to the media
    // directory: deleting a source also prevents any future preview requests.
    struct Entry { std::filesystem::path path; std::string etag, bytes; };
    thread_local std::deque<Entry> cache;
    thread_local size_t cachedBytes = 0;
    if (!privacy) {
        for (const auto& item : cache)
            if (item.path == path && item.etag == sourceEtag) return item.bytes;
    }
    auto bytes = render(path);
    if (bytes.empty() || bytes.size() >= std::filesystem::file_size(path)) return {};
    if (!privacy) {
        while (!cache.empty() && (cache.size()>=512 || cachedBytes+bytes.size()>24*1024*1024)) {
            cachedBytes -= cache.front().bytes.size();
            cache.pop_front();
        }
        cache.push_back({path,sourceEtag,bytes});
        cachedBytes += bytes.size();
    }
    return bytes;
}
}
