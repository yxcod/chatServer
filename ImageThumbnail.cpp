#include "ImageThumbnail.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <deque>
#include <vector>
#include <fstream>
#include <mutex>
#include <sstream>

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
unsigned budget(unsigned side) {
    return (side == 128 ? 10u : side == 320 ? 30u : side == 960 ? 120u : 60u) * 1024;
}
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

std::string render(const std::filesystem::path& path, unsigned maxSide) {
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
    const auto scale = [divisor, maxSide](unsigned n) {return (std::max)(1u, (n*maxSide+divisor/2)/divisor);};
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
    if (out.size()>budget(maxSide)) out = encode(factory.Get(), width, height, data.data(), 0.48f);
    return out;
}
#elif defined(__APPLE__)
// Native ImageIO for local builds and regression tests.
template<class T> struct ScopedCF {
    T ref;
    ~ScopedCF() { if (ref) CFRelease(ref); }
};
std::string render(const std::filesystem::path& path, unsigned maxSide) {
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
        if (length<=budget(maxSide) || quality<0.5)
            return {reinterpret_cast<const char*>(CFDataGetBytePtr(data.ref)),static_cast<size_t>(length)};
    }
    return {};
}
#else
std::string render(const std::filesystem::path&, unsigned) { return {}; }
#endif
}

namespace {
namespace fs = std::filesystem;
constexpr unsigned sizes[] = {128, 320, 448, 960};
constexpr unsigned maxEntry = 128 * 1024;
// Sidecars must follow the source volume, including for .uploading files.
// Existing media under the original working directory keeps its old markers.
fs::path previewRoot(const fs::path& path) {
    const auto owner = path.parent_path();
    const auto category = owner.parent_path();
    const auto base = category.parent_path();
    if (!base.empty() && base.filename().string().rfind("BigChatMedia-",0)==0)
        return base / ".bigchat-previews-v2";
    return "./.bigchat-previews-v2";
}
std::mutex diskMutex;

fs::path marker(const std::string& tag, const fs::path& source) {
    // Version is generated locally from file size and mtime, never a URL.
    return previewRoot(source) / (tag.substr(1, tag.size()-2) + ".private");
}

std::string identity(const fs::path& path, unsigned side) {
    return fs::absolute(path).lexically_normal().generic_u8string() + "|" + std::to_string(side) + "|";
}

// Fixed slots avoid a directory scan, an unbounded index or a cleanup thread.
// Collisions only evict an entry. Always compare the full key before use.
fs::path slot(const std::string& id, const fs::path& path) {
    std::uint32_t hash = 2166136261u;
    for (unsigned char c : id) hash = (hash ^ c) * 16777619u;
    return previewRoot(path) / (std::to_string(hash % 16384) + ".bcp");
}

std::string readDisk(const fs::path& path, const std::string& id, const std::string& tag) {
    std::lock_guard<std::mutex> lock(diskMutex);
    std::ifstream file(slot(id,path), std::ios::binary | std::ios::ate);
    if (!file) return {};
    const auto length = static_cast<std::streamoff>(file.tellg());
    const auto key = id + tag + "\n";
    if (length <= static_cast<std::streamoff>(key.size()+4) || length > maxEntry) return {};
    std::string data(static_cast<size_t>(length), '\0');
    file.seekg(0);
    if (!file.read(data.data(), length) || data.compare(0, key.size(), key) != 0 ||
        data.compare(key.size(), 2, "\xff\xd8") || data.compare(data.size()-2, 2, "\xff\xd9")) return {};
    return data.substr(key.size());
}

void saveDisk(const fs::path& path, const std::string& id, const std::string& tag,
              const std::string& bytes) {
    if (id.size()+tag.size()+1+bytes.size() > maxEntry) return;
    std::lock_guard<std::mutex> lock(diskMutex);
    if (version(path) != tag || isPrivate(tag,path)) return;
    std::error_code ec;
    const auto root = previewRoot(path);
    const auto free = fs::space(path.parent_path().empty()?fs::path("."):path.parent_path(),ec);
    if (ec || free.available < 10ULL*1024*1024*1024 + maxEntry) return;
    fs::create_directories(root, ec);
    if (ec) return;
    const auto target = slot(id,path);
    const auto temp = root / "pending.tmp";
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    if (!file) return;
    file << id << tag << '\n' << bytes;
    file.close();
    if (file) fs::rename(temp, target, ec);
    if (!file || ec) fs::remove(temp, ec);
}
}

unsigned sideFor(const std::string& requested) {
    for (unsigned size : sizes) if (requested == std::to_string(size)) return size;
    return 448;
}

unsigned uploadSide(const std::string& name) {
    if (name.rfind("head_", 0) == 0 || name == "head.jpg") return 128;
    if (name.find("_space_cover_") != std::string::npos) return 960;
    if (name.find("_moment_") != std::string::npos) return 320;
    return 448;
}

std::string version(const fs::path& path) {
    std::ostringstream stream;
    stream << '"' << std::hex << fs::file_size(path) << '-'
           << static_cast<long long>(fs::last_write_time(path).time_since_epoch().count()) << '"';
    return stream.str();
}

std::string validator(const std::string& sourceVersion, unsigned side) {
    if (!side) return sourceVersion;
    return "\"thumb2-" + std::to_string(side) + "-" + sourceVersion.substr(1);
}

std::optional<ByteRange> rangeFor(std::size_t total, const std::string& range,
    const std::string& ifRange, const std::string& tag, bool privacy) {
    if (!total || privacy || range.compare(0, 6, "bytes=") != 0 ||
        (!ifRange.empty() && ifRange != tag)) return {};
    const auto dash = range.find('-', 6);
    if (dash == std::string::npos) return {};
    auto parse = [&](size_t begin, size_t end, size_t& value) {
        const auto stop = range.data() + end;
        const auto result = std::from_chars(range.data()+begin, stop, value);
        return result.ec == std::errc{} && result.ptr == stop;
    };
    size_t start = 0, end = total-1;
    if (!parse(6, dash, start) || start >= total) return {};
    if (dash+1 < range.size() && !parse(dash+1, range.size(), end)) return {};
    end = (std::min)(end, total-1);
    if (end < start) return {};
    return ByteRange{start, end-start+1, "bytes " + std::to_string(start) + "-" +
        std::to_string(end) + "/" + std::to_string(total)};
}

bool markPrivate(const fs::path& path) noexcept {
    try {
        fs::create_directories(previewRoot(path));
        return std::ofstream(marker(version(path),path), std::ios::binary).good();
    } catch (...) { return false; }
}

bool isPrivate(const std::string& sourceVersion, const fs::path& source) {
    std::error_code ec;
    return fs::exists(marker(sourceVersion,source), ec) || ec;
}

void forgetPrivate(const std::string& sourceVersion, const fs::path& source) noexcept {
    try { fs::remove(marker(sourceVersion,source)); } catch (...) {}
}

void erase(const fs::path& path) noexcept {
    try {
        std::lock_guard<std::mutex> lock(diskMutex);
        for (unsigned size : sizes) {
            const auto id = identity(path, size);
            const auto target = slot(id,path);
            std::ifstream file(target, std::ios::binary);
            std::string prefix(id.size(), '\0');
            if (file.read(prefix.data(), prefix.size()) && prefix == id) {
                file.close();
                fs::remove(target);
            }
        }
    } catch (...) {} // Best effort. Serving still requires the source file.
}

std::string jpeg(const fs::path& path, const std::string& sourceEtag,
                 bool privacy, unsigned side) {
    struct Entry { std::string id, tag, bytes; };
    thread_local std::deque<Entry> cache;
    thread_local size_t cachedBytes = 0;
    side = sideFor(std::to_string(side));
    if (privacy || isPrivate(sourceEtag,path)) {
        auto bytes = render(path, side);
        return bytes.size() < fs::file_size(path) ? bytes : std::string{};
    }
    const auto id = identity(path, side);
    for (const auto& item : cache)
        if (item.id == id && item.tag == sourceEtag) return item.bytes;
    auto bytes = readDisk(path,id, sourceEtag);
    if (bytes.empty()) {
        bytes = render(path, side);
        if (bytes.empty() || bytes.size() >= fs::file_size(path)) return {};
        saveDisk(path, id, sourceEtag, bytes);
    }
    while (!cache.empty() && (cache.size() >= 512 || cachedBytes+bytes.size() > 24*1024*1024)) {
        cachedBytes -= cache.front().bytes.size();
        cache.pop_front();
    }
    cachedBytes += bytes.size();
    cache.push_back({id, sourceEtag, bytes});
    return bytes;
}
}
