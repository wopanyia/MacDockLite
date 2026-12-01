#include "pch.h"

#include "core/Log.h"
#include "core/StringUtil.h"
#include "shell/AppResolver.h"
#include "shell/IconCache.h"
#include "shell/IconExtractor.h"

namespace {

// 将顶部向下的 32bpp HBITMAP 转换为预乘 BGRA 缓冲。
IconBitmap HBitmapToPremultipliedBgra(HBITMAP hbmp) {
    IconBitmap result;
    if (!hbmp) return result;

    BITMAP bm{};
    if (GetObjectW(hbmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) return result;

    const int w = bm.bmWidth;
    const int h = bm.bmHeight;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> raw(static_cast<size_t>(w) * h * 4, 0);
    HDC hdc = GetDC(nullptr);
    const int lines = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(h), raw.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines == 0) return result;

    bool anyAlpha = false;
    bool anyNonZeroRgb = false;
    for (size_t i = 0; i < raw.size(); i += 4) {
        if (raw[i + 3] != 0) {
            anyAlpha = true;
            break;
        }
        if (raw[i] | raw[i + 1] | raw[i + 2]) anyNonZeroRgb = true;
    }

    if (!anyAlpha && anyNonZeroRgb) {
        for (size_t i = 0; i < raw.size(); i += 4) raw[i + 3] = 255;
    } else {
        for (size_t i = 0; i < raw.size(); i += 4) {
            const uint32_t a = raw[i + 3];
            if (a == 0) {
                raw[i + 0] = raw[i + 1] = raw[i + 2] = 0;
            } else if (a < 255) {
                raw[i + 0] = static_cast<uint8_t>((raw[i + 0] * a + 127) / 255);
                raw[i + 1] = static_cast<uint8_t>((raw[i + 1] * a + 127) / 255);
                raw[i + 2] = static_cast<uint8_t>((raw[i + 2] * a + 127) / 255);
            }
        }
    }

    result.width = w;
    result.height = h;
    result.bgra = std::move(raw);
    return result;
}

IconBitmap ExtractHIcon(HICON hIcon, int targetSize) {
    if (!hIcon) return {};
    ICONINFO ii{};
    if (!GetIconInfo(hIcon, &ii)) return {};

    BITMAP bm{};
    int w = targetSize;
    int h = targetSize;
    if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        w = bm.bmWidth;
        h = bm.bmHeight;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memDc = CreateCompatibleDC(nullptr);
    HBITMAP dib = CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    IconBitmap out;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(memDc, dib);
        DrawIconEx(memDc, 0, 0, hIcon, w, h, 0, nullptr, DI_NORMAL);
        SelectObject(memDc, old);

        const size_t bytes = static_cast<size_t>(w) * h * 4;
        std::vector<uint8_t> buf(bytes);
        std::memcpy(buf.data(), bits, bytes);
        for (size_t i = 0; i < bytes; i += 4) {
            const uint32_t a = buf[i + 3];
            if (a == 0) {
                buf[i + 0] = buf[i + 1] = buf[i + 2] = 0;
            } else if (a < 255) {
                buf[i + 0] = static_cast<uint8_t>((buf[i + 0] * a + 127) / 255);
                buf[i + 1] = static_cast<uint8_t>((buf[i + 1] * a + 127) / 255);
                buf[i + 2] = static_cast<uint8_t>((buf[i + 2] * a + 127) / 255);
            }
        }
        out.width = w;
        out.height = h;
        out.bgra = std::move(buf);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(memDc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return out;
}

IconBitmap DecodeImageFileWic(const std::wstring& path) {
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
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return {};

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

int ParseNumberAfter(const std::wstring& s, const std::wstring& key) {
    const size_t pos = s.find(key);
    if (pos == std::wstring::npos) return 0;
    return _wtoi(s.c_str() + pos + key.size());
}

// 在 UWP 包的资源目录中按 MRT 命名规则挑选最高分辨率的透明未加底板 PNG（targetsize / scale）。
std::wstring FindBestMrtPng(const std::wstring& baseAssetPath) {
    const std::filesystem::path p(baseAssetPath);
    const std::filesystem::path dir = p.parent_path();
    const std::wstring stem = p.stem().wstring();
    const std::wstring ext = p.extension().wstring();
    if (dir.empty() || stem.empty()) return {};

    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return {};

    std::wstring bestPath;
    int bestScore = -1;

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::wstring fname = entry.path().filename().wstring();
        if (fname.size() < stem.size() + ext.size()) continue;
        if (_wcsnicmp(fname.c_str(), stem.c_str(), stem.size()) != 0) continue;
        if (_wcsicmp(entry.path().extension().c_str(), ext.c_str()) != 0) continue;

        std::wstring lower = fname;
        CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
        if (lower.find(L"contrast-black") != std::wstring::npos ||
            lower.find(L"contrast-white") != std::wstring::npos) {
            continue;
        }

        int score = 0;
        if (lower.find(L"altform-unplated") != std::wstring::npos) score += 10000;
        if (lower.find(L"altform-lightunplated") != std::wstring::npos) score += 8000;

        if (const int ts = ParseNumberAfter(lower, L"targetsize-"); ts > 0) {
            score += (ts <= 256 ? ts * 20 : 256 * 20 - (ts - 256));
        } else if (const int sc = ParseNumberAfter(lower, L"scale-"); sc > 0) {
            score += sc * 5;
        } else {
            score += 100;
        }

        if (score > bestScore) {
            bestScore = score;
            bestPath = entry.path().wstring();
        }
    }
    return bestPath;
}

std::wstring ReadPropString(IPropertyStore* ps, const GUID& fmtid, DWORD pid) {
    PROPERTYKEY pk{fmtid, pid};
    PROPVARIANT pv{};
    PropVariantInit(&pv);
    std::wstring out;
    if (SUCCEEDED(ps->GetValue(pk, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        out = pv.pwszVal;
    }
    PropVariantClear(&pv);
    return out;
}

IconBitmap ExtractFromAppsFolder(const std::wstring& aumid) {
    winrt::com_ptr<IShellItem2> item;
    if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, aumid.c_str(), IID_PPV_ARGS(item.put()))) ||
        !item) {
        return {};
    }

    winrt::com_ptr<IPropertyStore> ps;
    if (SUCCEEDED(item->GetPropertyStore(GPS_DEFAULT, IID_PPV_ARGS(ps.put()))) && ps) {
        // PKEY_AppUserModel_PackageInstallPath: {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 15
        // PKEY_Tile_SmallLogoPath: {86D40B4D-9069-443C-819A-2A54090DCCEC}, 2
        constexpr GUID kAppUserModel = {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}};
        constexpr GUID kTile = {0x86D40B4D, 0x9069, 0x443C, {0x81, 0x9A, 0x2A, 0x54, 0x09, 0x0D, 0xCC, 0xEC}};

        const std::wstring pkgDir = ReadPropString(ps.get(), kAppUserModel, 15);
        const std::wstring logoRel = ReadPropString(ps.get(), kTile, 2);
        if (!pkgDir.empty() && !logoRel.empty()) {
            const std::wstring baseAsset = pkgDir + L"\\" + logoRel;
            const std::wstring bestPng = FindBestMrtPng(baseAsset);
            if (!bestPng.empty()) {
                IconBitmap bmp = DecodeImageFileWic(bestPng);
                if (!bmp.Empty()) return bmp;
            }
            if (GetFileAttributesW(baseAsset.c_str()) != INVALID_FILE_ATTRIBUTES) {
                IconBitmap bmp = DecodeImageFileWic(baseAsset);
                if (!bmp.Empty()) return bmp;
            }
        }
    }
    return {};
}

IconBitmap ExtractViaPrivateExe(const std::wstring& exePath, int desiredSize) {
    HICON hIcon = nullptr;
    UINT iconId = 0;
    const UINT count = PrivateExtractIconsW(exePath.c_str(), 0, desiredSize, desiredSize, &hIcon, &iconId, 1, 0);
    if (count > 0 && hIcon) {
        IconBitmap bmp = ExtractHIcon(hIcon, desiredSize);
        DestroyIcon(hIcon);
        if (!bmp.Empty()) return bmp;
    }
    return {};
}

IconBitmap ExtractViaShellItem(const std::wstring& pathOrShellUri, int size) {
    winrt::com_ptr<IShellItemImageFactory> factory;
    HRESULT hr = SHCreateItemFromParsingName(pathOrShellUri.c_str(), nullptr, IID_PPV_ARGS(factory.put()));
    if (FAILED(hr) || !factory) return {};

    HBITMAP hbmp = nullptr;
    const SIZE sz{size, size};
    hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp);
    if (FAILED(hr) || !hbmp) {
        hr = factory->GetImage(sz, SIIGBF_RESIZETOFIT, &hbmp);
    }
    if (FAILED(hr) || !hbmp) return {};

    IconBitmap bmp = HBitmapToPremultipliedBgra(hbmp);
    DeleteObject(hbmp);
    return bmp;
}

IconBitmap ExtractViaJumboList(const std::wstring& path, int desiredSize) {
    SHFILEINFOW sfi{};
    if (!SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) return {};

    winrt::com_ptr<IImageList> imageList;
    if (FAILED(SHGetImageList(SHIL_JUMBO, IID_PPV_ARGS(imageList.put()))) || !imageList) return {};

    HICON hIcon = nullptr;
    if (FAILED(imageList->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) || !hIcon) return {};
    IconBitmap bmp = ExtractHIcon(hIcon, desiredSize);
    DestroyIcon(hIcon);
    return bmp;
}

IconBitmap FallbackAppIcon(int size) {
    SHSTOCKICONINFO sii{};
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_APPLICATION, SHGSI_ICON | SHGSI_LARGEICON, &sii)) && sii.hIcon) {
        IconBitmap bmp = ExtractHIcon(sii.hIcon, size);
        DestroyIcon(sii.hIcon);
        if (!bmp.Empty()) return bmp;
    }

    IconBitmap bmp;
    bmp.width = size;
    bmp.height = size;
    bmp.bgra.resize(static_cast<size_t>(size) * size * 4, 0);
    const float half = size * 0.5f;
    const float radius = size * 0.22f;
    const float extent = half - size * 0.08f;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float dx = std::fabs(x + 0.5f - half) - (extent - radius);
            const float dy = std::fabs(y + 0.5f - half) - (extent - radius);
            const float sdf = std::sqrt(std::max(dx, 0.0f) * std::max(dx, 0.0f) +
                                        std::max(dy, 0.0f) * std::max(dy, 0.0f)) +
                              std::min(std::max(dx, dy), 0.0f) - radius;
            const float alpha = std::clamp(0.5f - sdf, 0.0f, 1.0f);
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            const auto a = static_cast<uint8_t>(std::lround(alpha * 220.0f));
            bmp.bgra[idx + 0] = static_cast<uint8_t>(a * 210 / 255);
            bmp.bgra[idx + 1] = static_cast<uint8_t>(a * 145 / 255);
            bmp.bgra[idx + 2] = static_cast<uint8_t>(a * 90 / 255);
            bmp.bgra[idx + 3] = a;
        }
    }
    return bmp;
}

}  // namespace

IconBitmap IconExtractor::Extract(const std::wstring& target, int desiredSizePx) {
    const std::wstring cacheKey = IconCache::MakeKey(target, desiredSizePx);
    if (IconBitmap cached = IconCache::Load(cacheKey); !cached.Empty()) return cached;

    const std::wstring expanded = Str::ExpandEnv(target);

    // 1. 解析内置协议与 shell:AppsFolder\... UWP 应用
    std::wstring aumid;
    if (_wcsnicmp(expanded.c_str(), L"ms-settings:", 12) == 0) {
        aumid = L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
    } else if (_wcsnicmp(expanded.c_str(), L"shell:AppsFolder\\", 17) == 0) {
        aumid = expanded.substr(17);
    }

    // 2. 处理 WindowsApps App Execution Alias（如 wt.exe / mspaint.exe）
    std::wstring realExe;
    if (aumid.empty() && AppResolver::ResolveAppExecAlias(expanded, aumid, realExe)) {
        if (!realExe.empty()) {
            if (IconBitmap bmp = ExtractViaPrivateExe(realExe, desiredSizePx); !bmp.Empty()) {
                IconCache::Save(cacheKey, bmp);
                return bmp;
            }
        }
    }

    // 3. 对 UWP 应用优先从包资源直接解码最高分辨率 PNG（避免白纸占位和方形磁贴背景）
    if (!aumid.empty()) {
        if (IconBitmap bmp = ExtractFromAppsFolder(aumid); !bmp.Empty()) {
            IconCache::Save(cacheKey, bmp);
            return bmp;
        }
    }

    // 4. 常规 Win32 .exe / .lnk / 文件夹
    const std::wstring& queryPath = realExe.empty() ? expanded : realExe;
    if (IconBitmap bmp = ExtractViaShellItem(queryPath, desiredSizePx); !bmp.Empty()) {
        IconCache::Save(cacheKey, bmp);
        return bmp;
    }
    if (IconBitmap bmp = ExtractViaPrivateExe(queryPath, desiredSizePx); !bmp.Empty()) {
        IconCache::Save(cacheKey, bmp);
        return bmp;
    }
    if (IconBitmap bmp = ExtractViaJumboList(queryPath, desiredSizePx); !bmp.Empty()) {
        IconCache::Save(cacheKey, bmp);
        return bmp;
    }

    LOG(L"IconExtractor: using fallback icon for %s", target.c_str());
    return FallbackAppIcon(desiredSizePx);
}

IconBitmap IconExtractor::FromHIcon(HICON hIcon, int targetSize) {
    return ExtractHIcon(hIcon, targetSize);
}

IconBitmap IconExtractor::ExtractStock(SHSTOCKICONID siid, int desiredSizePx) {
    wchar_t stockKey[64]{};
    swprintf_s(stockKey, L"stock://%d|%d", static_cast<int>(siid), desiredSizePx);
    if (IconBitmap cached = IconCache::Load(stockKey); !cached.Empty()) return cached;

    SHSTOCKICONINFO sii{};
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(siid, SHGSI_SYSICONINDEX, &sii))) {
        winrt::com_ptr<IImageList> imageList;
        if (SUCCEEDED(SHGetImageList(SHIL_JUMBO, IID_PPV_ARGS(imageList.put()))) && imageList) {
            HICON hIcon = nullptr;
            if (SUCCEEDED(imageList->GetIcon(sii.iSysImageIndex, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                IconBitmap bmp = ExtractHIcon(hIcon, desiredSizePx);
                DestroyIcon(hIcon);
                if (!bmp.Empty()) {
                    IconCache::Save(stockKey, bmp);
                    return bmp;
                }
            }
        }
    }

    sii = {};
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(siid, SHGSI_ICON | SHGSI_LARGEICON, &sii)) && sii.hIcon) {
        IconBitmap bmp = ExtractHIcon(sii.hIcon, desiredSizePx);
        DestroyIcon(sii.hIcon);
        if (!bmp.Empty()) {
            IconCache::Save(stockKey, bmp);
            return bmp;
        }
    }
    return FallbackAppIcon(desiredSizePx);
}

IconBitmap IconExtractor::ExtractForWindow(HWND hwnd, const std::wstring& exePath,
                                           const std::wstring& aumid, int desiredSizePx) {
    if (!aumid.empty()) {
        if (IconBitmap bmp = Extract(L"shell:AppsFolder\\" + aumid, desiredSizePx); !bmp.Empty()) return bmp;
    }
    if (!exePath.empty()) {
        if (IconBitmap bmp = Extract(exePath, desiredSizePx); !bmp.Empty()) return bmp;
    }
    if (hwnd && IsWindow(hwnd)) {
        DWORD_PTR res = 0;
        HICON hIcon = nullptr;
        if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 120, &res) && res) {
            hIcon = reinterpret_cast<HICON>(res);
        }
        if (!hIcon) hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
        if (!hIcon && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 120, &res) && res) {
            hIcon = reinterpret_cast<HICON>(res);
        }
        if (hIcon) {
            if (IconBitmap bmp = ExtractHIcon(hIcon, desiredSizePx); !bmp.Empty()) return bmp;
        }
    }
    return FallbackAppIcon(desiredSizePx);
}

IconBitmap IconExtractor::ExtractFileImage(const std::wstring& imagePath, int desiredSizePx) {
    if (imagePath.empty()) return {};
    const std::wstring expanded = Str::ExpandEnv(imagePath);
    if (GetFileAttributesW(expanded.c_str()) == INVALID_FILE_ATTRIBUTES) return {};

    const std::wstring cacheKey = IconCache::MakeKey(L"custom://" + expanded, desiredSizePx);
    if (IconBitmap cached = IconCache::Load(cacheKey); !cached.Empty()) return cached;

    IconBitmap bmp = DecodeImageFileWic(expanded);
    if (bmp.Empty()) bmp = ExtractViaPrivateExe(expanded, desiredSizePx);
    if (bmp.Empty()) bmp = ExtractViaShellItem(expanded, desiredSizePx);
    if (!bmp.Empty()) {
        IconCache::Save(cacheKey, bmp);
    }
    return bmp;
}
