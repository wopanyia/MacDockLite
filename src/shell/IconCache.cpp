#include "pch.h"

#include "core/Log.h"
#include "core/StringUtil.h"
#include "shell/IconCache.h"

namespace {

std::wstring g_cacheDir;

uint64_t Fnv1a64(std::wstring_view s) {
    uint64_t h = 14695981039346656037ULL;
    for (wchar_t ch : s) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring CacheFilePath(const std::wstring& key) {
    if (g_cacheDir.empty()) return {};
    wchar_t hex[24]{};
    swprintf_s(hex, L"%016llx.png", static_cast<unsigned long long>(Fnv1a64(key)));
    return g_cacheDir + L"\\" + hex;
}

}  // namespace

void IconCache::Init(const std::wstring& cacheDir) {
    g_cacheDir = cacheDir;
    if (!g_cacheDir.empty()) {
        SHCreateDirectoryExW(nullptr, g_cacheDir.c_str(), nullptr);
    }
}

std::wstring IconCache::MakeKey(const std::wstring& target, int desiredSizePx) {
    std::wstring expanded = Str::ExpandEnv(target);
    std::wstring lower = expanded;
    CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));

    uint64_t stamp = 0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(expanded.c_str(), GetFileExInfoStandard, &fad)) {
        stamp = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                fad.ftLastWriteTime.dwLowDateTime;
    }

    wchar_t suffix[64]{};
    swprintf_s(suffix, L"|%llu|%d", static_cast<unsigned long long>(stamp), desiredSizePx);
    return lower + suffix;
}

IconBitmap IconCache::Load(const std::wstring& cacheKey) {
    const std::wstring path = CacheFilePath(cacheKey);
    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return {};

    winrt::com_ptr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wic.put()))) ||
        !wic) {
        return {};
    }

    winrt::com_ptr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.put())) ||
        !decoder) {
        return {};
    }

    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put())) || !frame) return {};

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 512 || h > 512) return {};

    winrt::com_ptr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(converter.put())) || !converter) return {};
    if (FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return {};
    }

    IconBitmap bmp;
    bmp.width = static_cast<int>(w);
    bmp.height = static_cast<int>(h);
    bmp.bgra.resize(static_cast<size_t>(w) * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(bmp.bgra.size()), bmp.bgra.data()))) {
        return {};
    }
    return bmp;
}

void IconCache::Save(const std::wstring& cacheKey, const IconBitmap& bmp) {
    if (bmp.Empty()) return;
    const std::wstring path = CacheFilePath(cacheKey);
    if (path.empty()) return;

    winrt::com_ptr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wic.put()))) ||
        !wic) {
        return;
    }

    winrt::com_ptr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.put())) || !stream) return;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return;

    winrt::com_ptr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) || !encoder) return;
    if (FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache))) return;

    winrt::com_ptr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(frame.put(), nullptr)) || !frame) return;
    if (FAILED(frame->Initialize(nullptr))) return;
    if (FAILED(frame->SetSize(static_cast<UINT>(bmp.width), static_cast<UINT>(bmp.height)))) return;

    // PNG 规范采用非预乘 Alpha，写出前将 PBGRA 还原为 straight BGRA，避免半透明边缘变暗。
    std::vector<uint8_t> straight = bmp.bgra;
    for (size_t i = 0; i < straight.size(); i += 4) {
        const uint32_t a = straight[i + 3];
        if (a > 0 && a < 255) {
            straight[i + 0] = static_cast<uint8_t>(std::min<uint32_t>(255, (straight[i + 0] * 255 + a / 2) / a));
            straight[i + 1] = static_cast<uint8_t>(std::min<uint32_t>(255, (straight[i + 1] * 255 + a / 2) / a));
            straight[i + 2] = static_cast<uint8_t>(std::min<uint32_t>(255, (straight[i + 2] * 255 + a / 2) / a));
        }
    }

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return;
    if (FAILED(frame->WritePixels(static_cast<UINT>(bmp.height), static_cast<UINT>(bmp.width) * 4,
                                  static_cast<UINT>(straight.size()), straight.data()))) {
        return;
    }
    if (SUCCEEDED(frame->Commit())) {
        encoder->Commit();
    }
}
