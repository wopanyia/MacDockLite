#include "pch.h"

#include <propkey.h>

#include "core/Log.h"
#include "core/StringUtil.h"
#include "shell/AppScanner.h"
#include "shell/IconCache.h"

namespace {

std::wstring TakeCoString(PWSTR raw) {
    if (!raw) return {};
    std::wstring out(raw);
    CoTaskMemFree(raw);
    return out;
}

// 先小写化再比较，做一次粗糙但稳定的自然排序（资源管理器风格）。
bool CompareByName(const LaunchAppEntry& a, const LaunchAppEntry& b) {
    return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
}

}  // namespace

std::vector<LaunchAppEntry> AppScanner::ScanAll() {
    std::vector<LaunchAppEntry> entries;

    PIDLIST_ABSOLUTE folderPidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, 0, nullptr, &folderPidl)) || !folderPidl) {
        LOG(L"AppScanner: 无法取得 FOLDERID_AppsFolder");
        return entries;
    }

    winrt::com_ptr<IShellFolder> folder;
    const HRESULT bindHr = SHBindToObject(nullptr, folderPidl, nullptr, IID_PPV_ARGS(folder.put()));
    CoTaskMemFree(folderPidl);
    if (FAILED(bindHr) || !folder) {
        LOG(L"AppScanner: 绑定 AppsFolder 失败 hr=0x%08X", static_cast<unsigned>(bindHr));
        return entries;
    }

    winrt::com_ptr<IEnumIDList> enumList;
    if (FAILED(folder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN,
                                   enumList.put())) ||
        !enumList) {
        LOG(L"AppScanner: EnumObjects 失败");
        return entries;
    }

    std::unordered_set<std::wstring> seen;
    LPITEMIDLIST child = nullptr;
    ULONG fetched = 0;
    while (enumList->Next(1, &child, &fetched) == S_OK && fetched && child) {
        wchar_t nameBuf[260]{};
        STRRET strret{};
        std::wstring name;
        if (SUCCEEDED(folder->GetDisplayNameOf(child, SHGDN_NORMAL, &strret))) {
            if (SUCCEEDED(StrRetToBufW(&strret, child, nameBuf, ARRAYSIZE(nameBuf)))) {
                name = nameBuf;
            }
        }
        if (name.empty()) {
            CoTaskMemFree(child);
            continue;
        }

        winrt::com_ptr<IShellItem2> item;
        std::wstring target;
        if (SUCCEEDED(SHCreateItemWithParent(nullptr, folder.get(), child, IID_PPV_ARGS(item.put()))) && item) {
            // UWP 应用有 AppUserModelID；Win32 快捷方式没有（取到空串）。
            PWSTR aumid = nullptr;
            if (SUCCEEDED(item->GetString(PKEY_AppUserModel_ID, &aumid)) && aumid && *aumid) {
                target = L"shell:AppsFolder\\" + TakeCoString(aumid);
            } else {
                if (aumid) CoTaskMemFree(aumid);
                PWSTR parsing = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing) {
                    const std::wstring parsed = TakeCoString(parsing);
                    if (GetFileAttributesW(parsed.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        target = parsed;
                    } else {
                        target = L"shell:AppsFolder\\" + parsed;
                    }
                }
            }
        }
        CoTaskMemFree(child);

        if (target.empty()) continue;
        if (!seen.insert(target).second) continue;

        LaunchAppEntry entry;
        entry.name = name;
        entry.target = target;
        entry.iconHint = target;
        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), CompareByName);
    LOG(L"AppScanner: 枚举到 %zu 个应用", entries.size());
    return entries;
}

IconBitmap AppScanner::LoadIcon(const LaunchAppEntry& entry, int desiredPx) {
    if (entry.target.empty()) return {};

    const std::wstring key = IconCache::MakeKey(entry.iconHint, desiredPx);
    if (IconBitmap cached = IconCache::Load(key); !cached.Empty()) return cached;

    IconBitmap bmp = IconExtractor::Extract(entry.iconHint, desiredPx);
    if (!bmp.Empty()) IconCache::Save(key, bmp);
    return bmp;
}
