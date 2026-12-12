#include "pch.h"

#include <cwchar>

#include "core/Log.h"
#include "shell/TaskbarAppearance.h"

namespace {

// ══════════════════════ 安全路径：Win10 原生「透明效果」 ══════════════════════

constexpr wchar_t kPersonalizeKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kTransparencyValue[] = L"EnableTransparency";

bool ReadDword(HKEY key, const wchar_t* name, DWORD& out) {
    DWORD size = sizeof(out);
    DWORD type = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&out), &size) !=
        ERROR_SUCCESS) {
        return false;
    }
    return type == REG_DWORD && size == sizeof(out);
}

// 返回 true = 操作成功；changed 表示值真的变了（变了才需要广播，避免无谓的全系统同步消息）。
bool WriteNativeTransparency(bool on, bool& changed) {
    changed = false;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kPersonalizeKey, 0, nullptr, 0,
                        KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    DWORD current = 0;
    const bool hasValue = ReadDword(key, kTransparencyValue, current);
    const DWORD want = on ? 1u : 0u;

    bool ok = true;
    if (!hasValue || current != want) {
        ok = RegSetValueExW(key, kTransparencyValue, 0, REG_DWORD,
                            reinterpret_cast<const BYTE*>(&want), sizeof(want)) == ERROR_SUCCESS;
        changed = ok;
    }
    RegCloseKey(key);

    if (changed) {
        // 广播给 shell 重新读取。必须带超时：HWND_BROADCAST 会同步等待每个顶层窗口，
        // 只要有一个卡住就会把我们的 UI 线程一起拖死。
        DWORD_PTR unused = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                            reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 1200, &unused);
    }
    return ok;
}

// ══════════════════════ 实验路径：WCA 着色 ══════════════════════

constexpr int kWcaAccentPolicy = 19;

enum : int {
    kAccentDisabled = 0,
    kAccentEnableBlurBehind = 3,
    kAccentEnableAcrylicBlurBehind = 4,  // 仅 Win11 使用；Win10 上该路径有已知缺陷
    // 故意不使用 ACCENT_ENABLE_TRANSPARENTGRADIENT(2)：alpha=0 时任务栏完全不出图，
    // explorer 打开右键菜单 / 设置页时会在那条空白绘制路径上崩（实测必崩）。
};

struct AccentPolicy {
    int accentState = kAccentDisabled;
    int accentFlags = 2;
    DWORD gradientColor = 0;
    DWORD animationId = 0;
};

struct WindowCompositionAttributeData {
    int attribute = 0;
    void* data = nullptr;
    size_t sizeOfData = 0;
};

using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, WindowCompositionAttributeData*);

SetWindowCompositionAttributeFn ResolveApi() {
    static SetWindowCompositionAttributeFn fn = []() -> SetWindowCompositionAttributeFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) user32 = LoadLibraryW(L"user32.dll");
        if (!user32) return nullptr;
        return reinterpret_cast<SetWindowCompositionAttributeFn>(
            GetProcAddress(user32, "SetWindowCompositionAttribute"));
    }();
    return fn;
}

// 自己搓一份，避免依赖 winnt.h 里 PRTL_OSVERSIONINFOW 的可用性。
struct OsVersionInfo {
    ULONG size = 0;
    ULONG major = 0;
    ULONG minor = 0;
    ULONG build = 0;
    ULONG platformId = 0;
    wchar_t csd[128]{};
};
using RtlGetVersionFn = LONG(WINAPI*)(OsVersionInfo*);

ULONG WindowsBuildNumber() {
    static ULONG build = []() -> ULONG {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return 0;
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (!fn) return 0;
        OsVersionInfo vi{};
        vi.size = sizeof(vi);
        if (fn(&vi) != 0) return 0;
        return vi.build;
    }();
    return build;
}

bool IsWindows11() { return WindowsBuildNumber() >= 22000; }

bool IsTaskbarClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) return false;
    // 只认两个顶层任务栏窗口。**绝对不要**碰 TrayNotifyWnd（托盘通知区子窗口）：
    // 该窗口由 explorer 自己创建并持有内部状态，向它发未文档化的 WCA_ACCENT_POLICY
    // 会直接打崩 explorer（实测 ucrtbase __fastfail，任务栏反复重建 = 整屏黑闪）。
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

// 目标窗口必须属于 explorer.exe：句柄可能已被复用成别的进程的窗口。
bool OwnedByExplorer(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;
    if (pid == GetCurrentProcessId()) return false;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    wchar_t path[MAX_PATH]{};
    DWORD size = static_cast<DWORD>(ARRAYSIZE(path));
    const bool ok = QueryFullProcessImageNameW(proc, 0, path, &size) != FALSE;
    CloseHandle(proc);
    if (!ok) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"explorer.exe") == 0;
}

// 任务栏线程是否正处在「菜单 / 弹层 / 拖拽」状态。
// 结论：着色必须在这些状态之外施加，否则 explorer 会在 popup 与 accent 的组合路径上崩。
bool TaskbarHasActiveMenu() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return false;
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(tray, &pid);
    if (!tid) return false;
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    if (!GetGUIThreadInfo(tid, &info)) return false;
    if (info.hwndMenuOwner) return true;
    return (info.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE)) != 0;
}

// 任务栏深灰蓝底色（#1E1E22）。
constexpr DWORD kTaskbarTintRgb = 0x1E1E22;

void ApplyAccentToWindow(HWND hwnd, int transparencyPercent, bool acrylic) {
    if (!hwnd || !IsWindow(hwnd)) return;
    auto fn = ResolveApi();
    if (!fn) return;
    if (!IsTaskbarClass(hwnd) || !OwnedByExplorer(hwnd)) return;

    AccentPolicy policy{};
    // acrylic 只在 Win11 上会传进来（Configure 里已按 build 号降级）。
    policy.accentState = acrylic ? kAccentEnableAcrylicBlurBehind : kAccentEnableBlurBehind;

    const int pct = std::clamp(transparencyPercent, 0, 100);
    int alpha = static_cast<int>(std::lround((100 - pct) * 255.0 / 100.0));
    // 最低保留 1：绝对不要让任务栏变成「什么都不画」，那是崩溃触发条件。
    alpha = std::clamp(alpha, 1, 255);
    policy.gradientColor = (static_cast<DWORD>(alpha) << 24) | kTaskbarTintRgb;

    WindowCompositionAttributeData data{};
    data.attribute = kWcaAccentPolicy;
    data.data = &policy;
    data.sizeOfData = sizeof(policy);
    fn(hwnd, &data);
}

void RestoreAccentOnWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    auto fn = ResolveApi();
    if (!fn) return;
    if (!IsTaskbarClass(hwnd) || !OwnedByExplorer(hwnd)) return;

    AccentPolicy policy{};
    policy.accentState = kAccentDisabled;
    WindowCompositionAttributeData data{};
    data.attribute = kWcaAccentPolicy;
    data.data = &policy;
    data.sizeOfData = sizeof(policy);
    fn(hwnd, &data);
}

}  // namespace

TaskbarAppearance::~TaskbarAppearance() = default;

bool TaskbarAppearance::Initialize() {
    if (m_initialized) return m_supported;
    m_initialized = true;

    m_accentSupported = (ResolveApi() != nullptr);
    // 安全路径只依赖注册表，永远可用。
    m_supported = true;
    m_lastRestartTick = GetTickCount64();

    LOG(L"TaskbarAppearance: 初始化完成 build=%lu 原生透明=可用 accent着色=%s", WindowsBuildNumber(),
        m_accentSupported ? L"可用" : L"不可用");
    return m_supported;
}

void TaskbarAppearance::Configure(bool enabled, int transparencyPercent, bool acrylic,
                                  bool accentMode) {
    const Mode mode = accentMode ? Mode::Accent : Mode::Safe;
    const int pct = std::clamp(transparencyPercent, 0, 100);
    // Win10 上亚克力路径不可靠，强制降级（视觉上 BLURBEHIND 已足够接近）。
    const bool act = acrylic && IsWindows11();

    if (m_configured && m_enabled == enabled && m_transparency == pct && m_acrylic == act &&
        m_mode == mode) {
        return;
    }

    m_mode = mode;
    m_enabled = enabled;
    m_transparency = pct;
    m_acrylic = act;
    m_configured = true;
    Apply();
}

void TaskbarAppearance::Apply() {
    if (!m_supported) return;

    if (m_mode == Mode::Safe) {
        // 熔断只针对「深度透明」；系统原生透明任何时候都安全，不受熔断影响。
        if (!m_enabled) {
            // 关闭时只在我们确实改过系统设置的前提下恢复默认值（1），
            // 否则什么都不写 —— 绝不能让「Dock 没开透明」变成「把用户的系统透明关掉」。
            if (m_nativeTouched) {
                bool changed = false;
                WriteNativeTransparency(true, changed);
                m_nativeTouched = false;
                LOG(L"TaskbarAppearance[安全]: 关闭并恢复系统默认透明效果(changed=%d)", changed ? 1 : 0);
            }
            m_everApplied = false;
            m_pendingReapply = false;
            return;
        }

        bool changed = false;
        const bool ok = WriteNativeTransparency(true, changed);
        if (changed) m_nativeTouched = true;
        LOG(L"TaskbarAppearance[安全]: 系统原生透明效果 changed=%d ok=%d", changed ? 1 : 0, ok ? 1 : 0);
        // 安全路径从不触碰任务栏窗口，因此不存在「需要清理」的 accent 状态。
        m_everApplied = false;
        m_pendingReapply = false;
        return;
    }

    // ---- Accent 路径 ----
    if (m_circuitBroken) {
        LOG(L"TaskbarAppearance: 深度透明已熔断（曾判定为 explorer 崩溃源），本次运行内不再施加");
        return;
    }

    if (!m_accentSupported) {
        static bool logged = false;
        if (!logged) {
            LOG(L"TaskbarAppearance: 本系统没有 SetWindowCompositionAttribute，深度透明不可用，"
                L"已回退到系统原生透明");
            logged = true;
        }
        bool changed = false;
        WriteNativeTransparency(m_enabled, changed);
        m_everApplied = false;
        m_pendingReapply = false;
        return;
    }

    if (m_enabled) {
        HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (!primary || !IsWindowVisible(primary)) {
            m_pendingReapply = true;
            LOG(L"TaskbarAppearance: 任务栏当前不可见，推迟施加着色");
            return;
        }
        if (TaskbarHasActiveMenu()) {
            m_pendingReapply = true;
            LOG(L"TaskbarAppearance: 任务栏菜单/弹层活跃，推迟施加着色");
            return;
        }
    }

    // 关闭且从未施加过：什么消息都不发。新起的任务栏本来就是干净的，
    // 多此一举地发一条 ACCENT_DISABLED 只会增加一次打崩 explorer 的机会。
    if (!m_enabled && !m_everApplied) {
        m_pendingReapply = false;
        return;
    }

    ApplyToAllWindows(m_enabled, m_transparency, m_acrylic);
    if (m_enabled) m_everApplied = true;
    m_pendingReapply = false;
    m_pendingAttempts = 0;
    m_reapplyCooldown = 0.0f;
    LOG(L"TaskbarAppearance[深度]: 施加着色 enabled=%d transparency=%d%% alpha_min=1",
        m_enabled ? 1 : 0, m_transparency);
}

void TaskbarAppearance::ApplyToAllWindows(bool enabled, int transparencyPercent, bool acrylic) {
    HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (primary) {
        if (enabled) {
            ApplyAccentToWindow(primary, transparencyPercent, acrylic);
        } else {
            RestoreAccentOnWindow(primary);
        }
    }

    HWND secondary = nullptr;
    while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr)) !=
           nullptr) {
        if (enabled) {
            ApplyAccentToWindow(secondary, transparencyPercent, acrylic);
        } else {
            RestoreAccentOnWindow(secondary);
        }
    }
}

void TaskbarAppearance::Restore() {
    // 安全路径写的是用户自己的系统偏好，退出时**不**还原（擅自改回去更让人困惑）。
    if (m_mode == Mode::Accent && m_everApplied && m_supported && !m_circuitBroken) {
        ApplyToAllWindows(false, m_transparency, m_acrylic);
    }
    m_everApplied = false;
    m_pendingReapply = false;
}

void TaskbarAppearance::HandleExplorerRestart() {
    if (!m_supported || m_circuitBroken) return;

    const unsigned long long now = GetTickCount64();
    const unsigned long long gap =
        (m_lastRestartTick != 0 && now > m_lastRestartTick) ? (now - m_lastRestartTick) : 60001ULL;
    m_lastRestartTick = now;

    // 安全路径从不碰任务栏窗口，explorer 重启与我们无关，不做任何补偿。
    if (m_mode != Mode::Accent) return;

    if (gap < 60000ULL) {
        ++m_crashStrikes;
    } else {
        m_crashStrikes = 1;
    }

    if (m_crashStrikes >= 2) {
        m_circuitBroken = true;
        m_enabled = false;
        m_everApplied = false;
        m_pendingReapply = false;
        LOG(L"TaskbarAppearance: [熔断] explorer 在 %llu ms 内连续重启（第 %d 次），"
            L"判定为深度透明导致的崩溃循环，已停用并准备写回配置",
            gap, m_crashStrikes);
        if (m_circuitBreakCb) m_circuitBreakCb();
        return;
    }

    if (!m_enabled) return;
    if (TaskbarHasActiveMenu()) {
        m_pendingReapply = true;
        return;
    }
    ApplyToAllWindows(true, m_transparency, m_acrylic);
    m_everApplied = true;
}

void TaskbarAppearance::Tick(float dt, bool systemTaskbarHidden) {
    if (!m_supported || m_circuitBroken) return;
    // 只有 Accent 路径需要「延迟补一次」。安全路径写注册表是幂等的，不需要任何补偿。
    if (m_mode != Mode::Accent) return;
    if (m_reapplyCooldown > 0.0f) m_reapplyCooldown = std::max(0.0f, m_reapplyCooldown - dt);
    if (!m_pendingReapply || systemTaskbarHidden) return;
    if (m_pendingAttempts >= 3) {
        // 别再反复纠缠：任务栏长期不可见或菜单一直开着时，放弃这次补施加。
        m_pendingReapply = false;
        m_pendingAttempts = 0;
        return;
    }
    if (m_reapplyCooldown > 0.0f) return;

    HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!primary || !IsWindowVisible(primary) || TaskbarHasActiveMenu()) {
        ++m_pendingAttempts;
        m_reapplyCooldown = 0.8f;
        return;
    }

    m_pendingReapply = false;
    m_pendingAttempts = 0;
    ApplyToAllWindows(true, m_transparency, m_acrylic);
    m_everApplied = true;
    m_reapplyCooldown = 1.5f;
}

void TaskbarAppearance::ResetCircuit() {
    m_circuitBroken = false;
    m_crashStrikes = 0;
    m_lastRestartTick = GetTickCount64();
    m_pendingAttempts = 0;
    LOG(L"TaskbarAppearance: 熔断已重置（用户重新开启深度透明）");
}

void TaskbarAppearance::HardRestore() {
    // 只有确实施加过才需要清；否则新任务栏是干净的，不去打扰 explorer。
    if (m_accentSupported && m_everApplied && !m_circuitBroken) {
        ApplyToAllWindows(false, m_transparency, m_acrylic);
    }
    m_everApplied = false;
    m_pendingReapply = false;
    m_enabled = false;

    // 恢复 Win10 默认：透明效果开启。
    bool changed = false;
    WriteNativeTransparency(true, changed);
    m_nativeTouched = false;
    LOG(L"TaskbarAppearance: 已恢复任务栏默认外观(changed=%d)", changed ? 1 : 0);
}
