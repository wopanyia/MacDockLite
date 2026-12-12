#include "pch.h"

#include <propkey.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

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

bool ContainsNoCase(const std::wstring& haystack, const wchar_t* needle) {
    if (!needle || !*needle) return false;
    return StrStrIW(haystack.c_str(), needle) != nullptr;
}

bool EndsWithNoCase(const std::wstring& text, const wchar_t* suffix) {
    if (!suffix) return false;
    const size_t n = wcslen(suffix);
    if (text.size() < n) return false;
    return _wcsicmp(text.c_str() + text.size() - n, suffix) == 0;
}

// 只认真正的可执行文件。开始菜单里大量条目其实是 .chm 帮助、.pdf 手册、
// .url 网站、.txt 许可，这些不该出现在启动台。
bool IsExecutableTarget(const std::wstring& path) {
    return EndsWithNoCase(path, L".exe") || EndsWithNoCase(path, L".bat") ||
           EndsWithNoCase(path, L".cmd");
}

// 名称黑名单：卸载程序、帮助文档、更新器、诊断工具、官网链接等。
// 注意不要用 "log" 这种会误伤 Logitech 的短词。
bool IsJunkName(const std::wstring& name) {
    static const wchar_t* kBadWords[] = {
        L"卸载",       L"解除安装", L"uninstall",
        L"帮助",       L"help",     L"手册",      L"manual",
        L"教程",       L"tutorial", L"自述",      L"readme",
        L"文档",       L"documentation",
        L"许可",       L"license",  L"licence",
        L"更新",       L"update",   L"upgrade",
        L"诊断",       L"diagnos",  L"反馈",      L"feedback",
        L"官网",       L"官方网站", L"网站",      L"主页",
        L"website",    L"homepage", L"访问",
        L"日志",       L"log viewer", L"logfile",
        L"检查更新",   L"注册机",   L"激活工具",
    };
    for (const auto* word : kBadWords) {
        if (ContainsNoCase(name, word)) return true;
    }
    return false;
}

// 这些目录里的东西是系统管理工具，不是普通应用。
bool IsSystemToolFolder(const std::wstring& path) {
    static const wchar_t* kBadFolders[] = {
        L"\\Administrative Tools\\", L"\\Windows Administrative Tools\\",
        L"\\管理工具\\",             L"\\Accessibility\\",
        L"\\辅助功能\\",             L"\\System Tools\\",
    };
    for (const auto* folder : kBadFolders) {
        if (ContainsNoCase(path, folder)) return true;
    }
    return false;
}

// 从 .lnk 里取真实目标（exe）。取不到返回空。
std::wstring ResolveShortcut(const std::wstring& lnkPath) {
    winrt::com_ptr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(link.put()))) ||
        !link) {
        return {};
    }
    winrt::com_ptr<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(file.put()))) || !file) return {};
    if (FAILED(file->Load(lnkPath.c_str(), STGM_READ))) return {};

    wchar_t target[1024]{};
    if (SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) && target[0]) {
        return target;
    }
    return {};
}

// 自然排序（资源管理器风格）："Python 3.9" 排在 "Python 3.14" 之前。
bool CompareByName(const LaunchAppEntry& a, const LaunchAppEntry& b) {
    return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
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

    // 关键：只要 NONFOLDERS。带 FOLDERS 会把「程序组」文件夹和桌面文件夹一起枚举进来，
    // 那正是启动台里出现一堆文件/文件夹的根因。也不带 INCLUDEHIDDEN。
    winrt::com_ptr<IEnumIDList> enumList;
    if (FAILED(folder->EnumObjects(nullptr, SHCONTF_NONFOLDERS, enumList.put())) || !enumList) {
        LOG(L"AppScanner: EnumObjects 失败");
        return entries;
    }

    std::unordered_set<std::wstring> seenTargets;
    int rawCount = 0;
    int droppedAsFolder = 0;
    int droppedAsJunkName = 0;
    int droppedAsNonExe = 0;
    int droppedAsSystemTool = 0;
    int droppedAsDuplicate = 0;

    LPITEMIDLIST child = nullptr;
    ULONG fetched = 0;
    while (enumList->Next(1, &child, &fetched) == S_OK && fetched && child) {
        ++rawCount;

        wchar_t nameBuf[260]{};
        STRRET strret{};
        std::wstring name;
        if (SUCCEEDED(folder->GetDisplayNameOf(child, SHGDN_NORMAL, &strret))) {
            if (SUCCEEDED(StrRetToBufW(&strret, child, nameBuf, ARRAYSIZE(nameBuf)))) {
                name = nameBuf;
            }
        }

        std::wstring target;
        std::wstring dedupKey;
        bool viable = true;

        winrt::com_ptr<IShellItem2> item;
        if (SUCCEEDED(SHCreateItemWithParent(nullptr, folder.get(), child, IID_PPV_ARGS(item.put()))) &&
            item) {
            // 打包应用（UWP / MSIX）有 AppUserModelID，一定是可以启动的应用。
            PWSTR aumid = nullptr;
            if (SUCCEEDED(item->GetString(PKEY_AppUserModel_ID, &aumid)) && aumid && *aumid) {
                target = L"shell:AppsFolder\\" + TakeCoString(aumid);
                dedupKey = target;
            } else {
                if (aumid) CoTaskMemFree(aumid);

                std::wstring parsed;
                PWSTR parsing = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing) {
                    parsed = TakeCoString(parsing);
                }

                if (parsed.empty()) {
                    viable = false;
                } else if (IsSystemToolFolder(parsed)) {
                    ++droppedAsSystemTool;
                    viable = false;
                } else if (EndsWithNoCase(parsed, L".lnk")) {
                    const std::wstring resolved = ResolveShortcut(parsed);
                    if (!IsExecutableTarget(resolved)) {
                        ++droppedAsNonExe;
                        viable = false;
                    } else {
                        // 优先用 exe 直接启动，绕开 lnk 的参数/工作目录问题。
                        target = resolved;
                        dedupKey = resolved;
                    }
                } else if (IsExecutableTarget(parsed)) {
                    target = parsed;
                    dedupKey = parsed;
                } else {
                    // 文件夹或文档类条目：一律不进启动台。
                    ++droppedAsNonExe;
                    viable = false;
                }
            }
        } else {
            viable = false;
        }
        CoTaskMemFree(child);

        if (!viable || target.empty()) {
            if (name.empty()) ++droppedAsFolder;
            continue;
        }

        if (name.empty()) {
            // 没有显示名时退化为 exe 文件名（不含扩展名）。
            const wchar_t* base = PathFindFileNameW(target.c_str());
            name = base && *base ? base : target;
            const size_t dot = name.find_last_of(L'.');
            if (dot != std::wstring::npos && dot > 0) name.resize(dot);
        }

        if (IsJunkName(name)) {
            ++droppedAsJunkName;
            continue;
        }

        std::wstring lowerKey = dedupKey;
        CharLowerBuffW(lowerKey.data(), static_cast<DWORD>(lowerKey.size()));
        if (!seenTargets.insert(lowerKey).second) {
            ++droppedAsDuplicate;
            continue;
        }

        LaunchAppEntry entry;
        entry.name = std::move(name);
        entry.target = std::move(target);
        entry.iconHint = entry.target;
        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), CompareByName);
    LOG(L"AppScanner: 原始 %d 项 -> 保留 %zu 个应用（丢弃 非exe %d / 垃圾名 %d / 系统工具目录 %d / 重复 %d）",
        rawCount, entries.size(), droppedAsNonExe, droppedAsJunkName, droppedAsSystemTool,
        droppedAsDuplicate);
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
