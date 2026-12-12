#include "pch.h"

#include <propkey.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

#include "core/Log.h"
#include "core/StringUtil.h"
#include "shell/AppScanner.h"
#include "shell/IconCache.h"

// ═══════════════════════════════════════════════════════════════════════════
// 启动台的数据源 = 桌面
//
// 之前枚举的是 shell:AppsFolder（「所有应用」列表），那是给「应用启动器」用的，
// 里面混着卸载程序、CHM 帮助、PDF 手册、.url 网站、管理工具……用户看到的
// 就是「一堆乱七八糟的东西」。
// 现在照 Lume Desktop 的做法，只读 FOLDERID_Desktop + FOLDERID_PublicDesktop，
// 也就是用户桌面上真正摆着的那些文件夹 / 文件 / 快捷方式。
// ═══════════════════════════════════════════════════════════════════════════

namespace {

struct RawItem {
    std::wstring name;
    std::wstring path;
    bool isFolder = false;
};

std::wstring TakeCoString(PWSTR raw) {
    if (!raw) return {};
    std::wstring out(raw);
    CoTaskMemFree(raw);
    return out;
}

bool IsFilesystemPath(const std::wstring& path) {
    if (path.size() < 3) return false;
    const bool alpha = (path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z');
    const bool drive = alpha && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
    const bool unc = path.size() > 2 && path[0] == L'\\' && path[1] == L'\\';
    return drive || unc;
}

// 从某个已知文件夹里枚举直接子项。隐藏项和系统项由 Shell 直接过滤掉
// （不带 SHCONTF_INCLUDEHIDDEN 即可，desktop.ini 也因此不会出现）。
void CollectFrom(REFKNOWNFOLDERID folderId, std::vector<RawItem>& out) {
    PIDLIST_ABSOLUTE folderPidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(folderId, 0, nullptr, &folderPidl)) || !folderPidl) return;

    winrt::com_ptr<IShellFolder> folder;
    const HRESULT bindHr = SHBindToObject(nullptr, folderPidl, nullptr, IID_PPV_ARGS(folder.put()));
    CoTaskMemFree(folderPidl);
    if (FAILED(bindHr) || !folder) return;

    winrt::com_ptr<IEnumIDList> enumList;
    if (FAILED(folder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, enumList.put())) ||
        !enumList) {
        return;
    }

    LPITEMIDLIST child = nullptr;
    ULONG fetched = 0;
    while (enumList->Next(1, &child, &fetched) == S_OK && fetched && child) {
        // 文件夹属性：用来决定排序分组。
        SFGAOF attrs = SFGAO_FOLDER;
        PCUITEMID_CHILD children[1] = {child};
        const bool isFolder = folder->GetAttributesOf(1, children, &attrs) == S_OK &&
                              (attrs & SFGAO_FOLDER) != 0;

        wchar_t nameBuf[260]{};
        std::wstring name;
        STRRET strret{};
        if (SUCCEEDED(folder->GetDisplayNameOf(child, SHGDN_NORMAL, &strret))) {
            if (SUCCEEDED(StrRetToBufW(&strret, child, nameBuf, ARRAYSIZE(nameBuf)))) name = nameBuf;
        }

        std::wstring path;
        winrt::com_ptr<IShellItem2> item;
        if (SUCCEEDED(SHCreateItemWithParent(nullptr, folder.get(), child, IID_PPV_ARGS(item.put()))) &&
            item) {
            PWSTR parsing = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing) {
                path = TakeCoString(parsing);
            }
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &parsing)) && parsing) {
                const std::wstring filePath = TakeCoString(parsing);
                if (!filePath.empty()) path = filePath;
            }
        }
        CoTaskMemFree(child);

        // 只接受真实文件系统路径：桌面上的「这台电脑」「回收站」这类虚拟项没有路径，
        // 既打不开也给不了图标，直接丢掉。
        if (!IsFilesystemPath(path)) continue;
        if (name.empty()) name = PathFindFileNameW(path.c_str());
        if (name.empty()) continue;

        RawItem raw;
        raw.name = std::move(name);
        raw.path = std::move(path);
        raw.isFolder = isFolder;
        out.push_back(std::move(raw));
    }
}

bool EndsWithNoCase(const std::wstring& text, const wchar_t* suffix) {
    if (!suffix) return false;
    const size_t n = wcslen(suffix);
    if (text.size() < n) return false;
    return _wcsicmp(text.c_str() + text.size() - n, suffix) == 0;
}

// 桌面上经常出现这些系统自动生成的东西，不该占启动台的位置。
bool IsNoise(const RawItem& raw) {
    if (_wcsicmp(raw.name.c_str(), L"desktop.ini") == 0) return true;
    if (EndsWithNoCase(raw.path, L"\\desktop.ini")) return true;
    if (raw.name.size() >= 2 && raw.name[0] == L'~' && raw.name[1] == L'$') return true;
    return false;
}

// 资源管理器风格：文件夹在前，同类里按自然序（"Python 3.9" 在 "Python 3.14" 之前）。
bool CompareItems(const LaunchAppEntry& a, const LaunchAppEntry& b) {
    if (a.isFolder != b.isFolder) return a.isFolder;
    return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
}

}  // namespace

std::vector<LaunchAppEntry> AppScanner::ScanAll() {
    std::vector<RawItem> raw;
    CollectFrom(FOLDERID_Desktop, raw);
    CollectFrom(FOLDERID_PublicDesktop, raw);

    std::vector<LaunchAppEntry> entries;
    entries.reserve(raw.size());

    std::vector<std::wstring> seenPaths;
    seenPaths.reserve(raw.size());
    int dropped = 0;

    for (auto& item : raw) {
        if (IsNoise(item)) {
            ++dropped;
            continue;
        }

        std::wstring key = item.path;
        CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
        bool duplicate = false;
        for (const auto& seen : seenPaths) {
            if (seen == key) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            ++dropped;
            continue;
        }
        seenPaths.push_back(std::move(key));

        LaunchAppEntry entry;
        entry.name = std::move(item.name);
        entry.target = item.path;
        entry.iconHint = item.path;
        entry.isFolder = item.isFolder;
        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), CompareItems);
    LOG(L"AppScanner: 桌面条目 %zu 个（原始 %zu，跳过 %d）", entries.size(), raw.size(), dropped);
    return entries;
}

IconBitmap AppScanner::LoadIcon(const LaunchAppEntry& entry, int desiredPx) {
    if (entry.iconHint.empty()) return {};

    const std::wstring key = IconCache::MakeKey(entry.iconHint, desiredPx);
    if (IconBitmap cached = IconCache::Load(key); !cached.Empty()) return cached;

    IconBitmap bmp = IconExtractor::Extract(entry.iconHint, desiredPx);
    if (!bmp.Empty()) IconCache::Save(key, bmp);
    return bmp;
}
