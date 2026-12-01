#include "pch.h"

#include "core/Log.h"
#include "core/StringUtil.h"
#include "shell/AppResolver.h"
#include "shell/Launcher.h"

namespace {

bool TryShellExecute(const std::wstring& file, const std::wstring& args, const std::wstring& workDir,
                     const wchar_t* verb) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = verb;
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

bool TryActivateUwpAumid(const std::wstring& aumid) {
    if (aumid.empty()) return false;
    winrt::com_ptr<IApplicationActivationManager> aam;
    if (FAILED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(aam.put()))) ||
        !aam) {
        return false;
    }
    DWORD pid = 0;
    return SUCCEEDED(aam->ActivateApplication(aumid.c_str(), nullptr, AO_NONE, &pid));
}

void SplitCommandLine(const std::wstring& cmd, std::wstring& outExe, std::wstring& outArgs) {
    outExe.clear();
    outArgs.clear();
    std::wstring s = cmd;
    while (!s.empty() && s.front() == L' ') s.erase(s.begin());
    if (s.empty()) return;

    if (s.front() == L'"') {
        const size_t close = s.find(L'"', 1);
        if (close != std::wstring::npos) {
            outExe = s.substr(1, close - 1);
            if (close + 1 < s.size()) outArgs = s.substr(close + 1);
        } else {
            outExe = s.substr(1);
        }
    } else {
        const size_t exePos = AppResolver::NormalizeLower(s).find(L".exe");
        if (exePos != std::wstring::npos) {
            outExe = s.substr(0, exePos + 4);
            if (exePos + 4 < s.size()) outArgs = s.substr(exePos + 4);
        } else {
            const size_t sp = s.find(L' ');
            if (sp == std::wstring::npos) outExe = s;
            else {
                outExe = s.substr(0, sp);
                outArgs = s.substr(sp + 1);
            }
        }
    }
    while (!outArgs.empty() && outArgs.front() == L' ') outArgs.erase(outArgs.begin());
}

std::wstring SearchUninstallRegistry(const std::wstring& appName, const std::wstring& resolvedExePath) {
    const std::wstring wantName = AppResolver::NormalizeLower(appName);
    const std::wstring exeLower = AppResolver::NormalizeLower(resolvedExePath);
    const std::wstring exeDirLower =
        exeLower.empty() ? L"" : AppResolver::NormalizeLower(Str::ParentDirectory(resolvedExePath));
    const std::wstring exeStemLower =
        exeLower.empty() ? L"" : AppResolver::NormalizeLower(std::filesystem::path(resolvedExePath).stem().wstring());

    struct RegHive {
        HKEY root;
        const wchar_t* path;
    };
    static const RegHive kHives[] = {
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
    };

    std::wstring fuzzyMatchCmd;

    for (const auto& hv : kHives) {
        HKEY hRoot = nullptr;
        if (RegOpenKeyExW(hv.root, hv.path, 0, KEY_READ, &hRoot) != ERROR_SUCCESS) continue;

        wchar_t subName[256]{};
        for (DWORD idx = 0;; ++idx) {
            DWORD subLen = ARRAYSIZE(subName);
            if (RegEnumKeyExW(hRoot, idx, subName, &subLen, nullptr, nullptr, nullptr, nullptr) !=
                ERROR_SUCCESS) {
                break;
            }
            HKEY sub = nullptr;
            if (RegOpenKeyExW(hRoot, subName, 0, KEY_READ, &sub) != ERROR_SUCCESS) continue;

            auto readStr = [&](const wchar_t* valName) -> std::wstring {
                wchar_t buf[1024]{};
                DWORD cb = sizeof(buf);
                if (RegQueryValueExW(sub, valName, nullptr, nullptr, reinterpret_cast<BYTE*>(buf), &cb) ==
                    ERROR_SUCCESS) {
                    return buf;
                }
                return {};
            };

            const std::wstring dispName = readStr(L"DisplayName");
            const std::wstring uninst = readStr(L"UninstallString");
            const std::wstring instLoc = readStr(L"InstallLocation");
            const std::wstring dispIcon = readStr(L"DisplayIcon");
            RegCloseKey(sub);

            if (uninst.empty()) continue;

            const std::wstring dispLower = AppResolver::NormalizeLower(dispName);
            const std::wstring locLower = AppResolver::NormalizeLower(instLoc);
            const std::wstring iconLower = AppResolver::NormalizeLower(dispIcon);

            // 精确匹配可执行文件目录或图标路径
            if (!exeDirLower.empty() && exeDirLower.size() > 6) {
                if ((!locLower.empty() && exeDirLower.find(locLower) != std::wstring::npos) ||
                    (!iconLower.empty() && !exeLower.empty() && iconLower.find(exeLower) != std::wstring::npos)) {
                    RegCloseKey(hRoot);
                    return uninst;
                }
            }
            if (!wantName.empty() && dispLower == wantName) {
                RegCloseKey(hRoot);
                return uninst;
            }
            if (fuzzyMatchCmd.empty()) {
                if ((!wantName.empty() && wantName.size() >= 2 &&
                     (dispLower.find(wantName) != std::wstring::npos ||
                      wantName.find(dispLower) != std::wstring::npos) &&
                     !dispLower.empty()) ||
                    (!exeStemLower.empty() && exeStemLower.size() >= 3 &&
                     dispLower.find(exeStemLower) != std::wstring::npos)) {
                    fuzzyMatchCmd = uninst;
                }
            }
        }
        RegCloseKey(hRoot);
    }
    return fuzzyMatchCmd;
}

}  // namespace

bool Launcher::Launch(const std::wstring& target, const std::wstring& args) {
    if (target.empty()) return false;
    const std::wstring expanded = Str::ExpandEnv(target);
    const std::wstring workDir = Str::ParentDirectory(expanded);

    if (TryShellExecute(expanded, args, workDir, nullptr)) {
        return true;
    }
    if (TryShellExecute(expanded, args, workDir, L"open")) {
        return true;
    }
    if (_wcsnicmp(expanded.c_str(), L"shell:AppsFolder\\", 17) == 0) {
        if (TryActivateUwpAumid(expanded.substr(17))) {
            return true;
        }
    }
    if (args.empty() && TryShellExecute(L"explorer.exe", L"\"" + expanded + L"\"", L"", nullptr)) {
        return true;
    }

    LOG(L"Launcher: failed to launch (%lu) %s", GetLastError(), expanded.c_str());
    return false;
}

bool Launcher::ActivateWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    if (IsIconic(hwnd)) {
        ShowWindowAsync(hwnd, SW_RESTORE);
    }

    const HWND fg = GetForegroundWindow();
    const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD curThread = GetCurrentThreadId();

    bool attached = false;
    if (fgThread != 0 && fgThread != curThread) {
        attached = AttachThreadInput(curThread, fgThread, TRUE) != FALSE;
    }

    BringWindowToTop(hwnd);
    const bool ok = SetForegroundWindow(hwnd) != FALSE;

    if (attached) {
        AttachThreadInput(curThread, fgThread, FALSE);
    }
    return ok;
}

bool Launcher::MinimizeWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    return ShowWindowAsync(hwnd, SW_MINIMIZE) != FALSE;
}

HWND Launcher::ActivateOrToggleApp(const std::vector<HWND>& hwnds) {
    std::vector<HWND> valid;
    for (HWND h : hwnds) {
        if (h && IsWindow(h)) valid.push_back(h);
    }
    if (valid.empty()) return nullptr;

    const HWND fg = GetForegroundWindow();
    size_t fgIndex = valid.size();
    for (size_t i = 0; i < valid.size(); ++i) {
        if (valid[i] == fg) {
            fgIndex = i;
            break;
        }
    }

    if (fgIndex < valid.size()) {
        if (valid.size() == 1) {
            ShowWindowAsync(valid[0], SW_MINIMIZE);
            return valid[0];
        }
        ActivateWindow(valid[(fgIndex + 1) % valid.size()]);
        return nullptr;
    }

    for (HWND h : valid) {
        if (!IsIconic(h)) {
            ActivateWindow(h);
            return nullptr;
        }
    }
    ActivateWindow(valid[0]);
    return nullptr;
}

void Launcher::TileWindow(HWND hwnd, int mode) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    const RECT wa = mi.rcWork;
    const int waW = wa.right - wa.left;
    const int waH = wa.bottom - wa.top;

    if (mode == 3) {
        ShowWindow(hwnd, SW_MAXIMIZE);
        ActivateWindow(hwnd);
        return;
    }

    if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    RECT rc{};
    if (mode == 0) {
        GetWindowRect(hwnd, &rc);
        int w = std::min(static_cast<int>(rc.right - rc.left), static_cast<int>(waW * 0.82));
        int h = std::min(static_cast<int>(rc.bottom - rc.top), static_cast<int>(waH * 0.82));
        w = std::max(w, 420);
        h = std::max(h, 300);
        const int x = wa.left + (waW - w) / 2;
        const int y = wa.top + (waH - h) / 2;
        SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_SHOWWINDOW);
    } else if (mode == 1) {
        SetWindowPos(hwnd, nullptr, wa.left, wa.top, waW / 2, waH, SWP_NOZORDER | SWP_SHOWWINDOW);
    } else if (mode == 2) {
        SetWindowPos(hwnd, nullptr, wa.left + waW / 2, wa.top, waW - waW / 2, waH, SWP_NOZORDER | SWP_SHOWWINDOW);
    }
    ActivateWindow(hwnd);
}

void Launcher::SendWinKeyCombo(WORD vk) {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = vk;
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_LWIN;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

void Launcher::OpenQuickSettings() { SendWinKeyCombo('A'); }

void Launcher::OpenWifiFlyout() {
    if (!Launch(L"ms-availablenetworks:")) Launch(L"ms-settings:network-wifi");
}

void Launcher::OpenBluetoothSettings() { Launch(L"ms-settings:bluetooth"); }

void Launcher::FocusSystemTray() { SendWinKeyCombo('B'); }

std::wstring Launcher::ResolveShortcutTarget(const std::wstring& target) {
    std::wstring expanded = Str::ExpandEnv(target);
    if (expanded.size() > 4 &&
        _wcsicmp(expanded.c_str() + expanded.size() - 4, L".lnk") == 0 &&
        GetFileAttributesW(expanded.c_str()) != INVALID_FILE_ATTRIBUTES) {
        winrt::com_ptr<IShellLinkW> sl;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(sl.put()))) &&
            sl) {
            winrt::com_ptr<IPersistFile> pf;
            if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(pf.put()))) && pf &&
                SUCCEEDED(pf->Load(expanded.c_str(), STGM_READ))) {
                wchar_t realBuf[MAX_PATH * 2]{};
                if (SUCCEEDED(sl->GetPath(realBuf, ARRAYSIZE(realBuf), nullptr, SLGP_RAWPATH)) &&
                    realBuf[0]) {
                    const std::wstring realExp = Str::ExpandEnv(realBuf);
                    if (GetFileAttributesW(realExp.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        return realExp;
                    }
                }
            }
        }
    }
    return expanded;
}

bool Launcher::OpenFileLocation(const std::wstring& target) {
    // 1. 若是 shell:AppsFolder\<ExeOrPath>（Win32 注册在 AppsFolder 中的传统应用），尝试解析其可执行文件
    std::wstring candidate = Str::ExpandEnv(target);
    if (_wcsnicmp(candidate.c_str(), L"shell:AppsFolder\\", 17) == 0) {
        const std::wstring aumid = candidate.substr(17);
        // 部分 Win32 应用在 AppsFolder 的 AUMID 直接就是完整路径或带已知目录 GUID
        if (aumid.size() > 3 && aumid[1] == L':' &&
            GetFileAttributesW(aumid.c_str()) != INVALID_FILE_ATTRIBUTES) {
            candidate = aumid;
        } else if (!aumid.empty() && aumid.front() == L'{') {
            const size_t close = aumid.find(L'}');
            if (close != std::wstring::npos) {
                GUID kfid{};
                if (SUCCEEDED(CLSIDFromString(aumid.substr(0, close + 1).c_str(), &kfid))) {
                    const std::wstring base = Str::KnownFolder(kfid);
                    if (!base.empty()) {
                        const std::wstring joined = base + aumid.substr(close + 1);
                        if (GetFileAttributesW(joined.c_str()) != INVALID_FILE_ATTRIBUTES) {
                            candidate = joined;
                        }
                    }
                }
            }
        }
    }

    std::wstring path = ResolveShortcutTarget(candidate);
    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const auto resolved = AppResolver::ResolveConfigTarget(target);
        path = ResolveShortcutTarget(resolved.targetPath);
    }

    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // 若是 UWP 商店应用，打开系统应用目录供查看
        if (_wcsnicmp(candidate.c_str(), L"shell:AppsFolder\\", 17) == 0) {
            return Launch(L"explorer.exe", L"shell:AppsFolder");
        }
        return false;
    }

    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str());
    if (pidl) {
        const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
        if (SUCCEEDED(hr)) return true;
    }
    return Launch(L"explorer.exe", L"/select,\"" + path + L"\"");
}

bool Launcher::UninstallApp(const std::wstring& appName, const std::wstring& target, HWND ownerHwnd) {
    const std::wstring resolvedPath = ResolveShortcutTarget(target);
    const std::wstring uninstCmd = SearchUninstallRegistry(appName, resolvedPath);

    if (!uninstCmd.empty()) {
        const std::wstring prompt =
            L"确定要打开「" + appName + L"」的卸载向导吗？\n\n卸载命令：\n" + uninstCmd;
        if (MessageBoxW(ownerHwnd, prompt.c_str(), L"卸载应用", MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return false;
        }
        std::wstring exe, args;
        SplitCommandLine(uninstCmd, exe, args);
        if (!exe.empty() && Launch(exe, args)) {
            return true;
        }
    }

    // UWP / Microsoft Store 应用或绿色版软件：打开系统「已安装的应用」页直接管理卸载
    const std::wstring msg =
        L"正在为您打开 Windows「已安装的应用」设置页，可在列表中搜索「" + appName + L"」完成卸载。";
    MessageBoxW(ownerHwnd, msg.c_str(), L"卸载应用", MB_OK | MB_ICONINFORMATION);
    if (!Launch(L"ms-settings:appsfeatures")) {
        return Launch(L"appwiz.cpl");
    }
    return true;
}

void Launcher::CloseWindowsGracefully(const std::vector<HWND>& hwnds) {
    for (HWND h : hwnds) {
        if (h && IsWindow(h)) {
            PostMessageW(h, WM_CLOSE, 0, 0);
        }
    }
}

void Launcher::ForceQuitProcesses(const std::vector<DWORD>& pids) {
    for (DWORD pid : pids) {
        if (pid == 0 || pid == GetCurrentProcessId()) continue;
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
            TerminateProcess(h, 1);
            CloseHandle(h);
        }
    }
}

void Launcher::EmptyRecycleBin(HWND ownerHwnd) {
    SHEmptyRecycleBinW(ownerHwnd, nullptr, 0);
}

bool Launcher::MoveFilesToRecycleBin(const std::vector<std::wstring>& paths, HWND ownerHwnd) {
    if (paths.empty()) return false;

    winrt::com_ptr<IFileOperation> fileOp;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(fileOp.put()))) ||
        !fileOp) {
        return false;
    }

    fileOp->SetOwnerWindow(ownerHwnd);
    fileOp->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION);

    bool anyAdded = false;
    for (const auto& p : paths) {
        winrt::com_ptr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(item.put()))) && item) {
            if (SUCCEEDED(fileOp->DeleteItem(item.get(), nullptr))) {
                anyAdded = true;
            }
        }
    }
    if (!anyAdded) return false;
    return SUCCEEDED(fileOp->PerformOperations());
}

bool Launcher::ToggleDesktopIcons(bool hide) {
    // 桌面图标由 Progman 下的 SHELLDLL_DefView 子窗口承载。
    // 向其发送 WM_COMMAND (0x7402) 可在显示/隐藏之间切换；Progman 自身也要发一次。
    HWND progman = FindWindowW(L"Progman", nullptr);
    HWND defView = nullptr;
    if (progman) {
        // 若被 WorkerW 接管，SHELLDLL_DefView 可能不在 Progman 直接子窗口下，
        // 但绝大多数单屏场景仍在 Progman 下。发消息给两者最稳妥。
        defView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
    }
    if (!defView) {
        defView = FindWindowW(L"SHELLDLL_DefView", nullptr);
    }

    const UINT toggleMsg = 0x7402;  // WM_COMMAND 的桌面图标切换命令
    if (defView) {
        SendMessageW(defView, WM_COMMAND, toggleMsg, 0);
    }
    if (progman) {
        SendMessageW(progman, WM_COMMAND, toggleMsg, 0);
    }
    return hide;  // 由调用方维护期望状态
}

bool Launcher::SetAutoStart(bool enable) {
    constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t kValueName[] = L"MacDockLite";

    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return false;

    HKEY hKey = nullptr;
    if (enable) {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey,
                            nullptr) != ERROR_SUCCESS) {
            return false;
        }
        const std::wstring cmdLine = L"\"" + std::wstring(exePath) + L"\"";
        const auto bytes = static_cast<DWORD>((cmdLine.size() + 1) * sizeof(wchar_t));
        const LONG rc = RegSetValueExW(hKey, kValueName, 0, REG_SZ,
                                       reinterpret_cast<const BYTE*>(cmdLine.c_str()), bytes);
        RegCloseKey(hKey);
        return rc == ERROR_SUCCESS;
    }

    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, kValueName);
        RegCloseKey(hKey);
    }
    return true;
}
