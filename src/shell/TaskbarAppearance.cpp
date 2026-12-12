#include "pch.h"

#include <cstring>

#include "core/Log.h"
#include "shell/TaskbarAppearance.h"

namespace {

// ---- 未文档化的 WindowCompositionAttribute 协议（Win10/11 可用） ----
constexpr int kWcaAccentPolicy = 19;

enum : int {
    kAccentDisabled = 0,
    kAccentEnableGradient = 1,
    kAccentEnableTransparentGradient = 2,
    kAccentEnableBlurBehind = 3,
    kAccentEnableAcrylicBlurBehind = 4,
};

struct AccentPolicy {
    int accentState = kAccentDisabled;
    int accentFlags = 2;  // 2 = 允许渐变绘制，TranslucentTB 同款取值
    DWORD gradientColor = 0;
    DWORD animationId = 0;
};

struct WindowCompositionAttributeData {
    int attribute = 0;
    void* data = nullptr;
    size_t sizeOfData = 0;
};

using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, WindowCompositionAttributeData*);

SetWindowCompositionAttributeFn g_setCompositionAttr = nullptr;
std::atomic<bool> g_taskbarDirty{false};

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

bool IsTaskbarClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) return false;
    // 只认两个顶层任务栏窗口。**绝对不要**碰 TrayNotifyWnd（托盘通知区子窗口）：
    // 该窗口由 explorer 自己创建并持有内部状态，向它发未文档化的 WCA_ACCENT_POLICY
    // 会直接打崩 explorer（实测：任务栏/DWM 反复重建，整屏黑闪，ucrtbase __fastfail）。
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

// 目标窗口必须属于 explorer.exe：句柄可能已被复用成别的进程的窗口，
// 往陌生窗口发未文档化消息是崩溃/注入风险。
bool OwnedByExplorer(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;
    // 本进程当然不是 explorer，直接挡掉最常见的一种误伤。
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

// 任务栏着色的深灰蓝底色（#1E1E22），只影响半透明/亚克力档位。
constexpr DWORD kTaskbarTintRgb = 0x1E1E22;

void ApplyAccentToWindow(HWND hwnd, int transparencyPercent, bool acrylic) {
    if (!hwnd || !IsWindow(hwnd)) return;
    auto fn = ResolveApi();
    if (!fn) return;

    AccentPolicy policy{};
    const int pct = std::clamp(transparencyPercent, 0, 100);

    if (pct >= 100) {
        // 完全透明：必须用 TRANSPARENTGRADIENT，BLURBEHIND 在 alpha=0 时仍会残留一层灰。
        policy.accentState = kAccentEnableTransparentGradient;
        policy.gradientColor = 0x00000000;
    } else {
        policy.accentState = acrylic ? kAccentEnableAcrylicBlurBehind : kAccentEnableBlurBehind;
        // 透明度越高 -> alpha 越低（越清透）。
        const int alpha = static_cast<int>(std::lround((100 - pct) * 255.0 / 100.0));
        const DWORD rgb = kTaskbarTintRgb;
        policy.gradientColor = (static_cast<DWORD>(std::clamp(alpha, 0, 255)) << 24) | rgb;
    }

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

    AccentPolicy policy{};
    policy.accentState = kAccentDisabled;
    WindowCompositionAttributeData data{};
    data.attribute = kWcaAccentPolicy;
    data.data = &policy;
    data.sizeOfData = sizeof(policy);
    fn(hwnd, &data);
}

}  // namespace

TaskbarAppearance::~TaskbarAppearance() {
    if (m_hook) {
        UnhookWinEvent(m_hook);
        m_hook = nullptr;
    }
}

bool TaskbarAppearance::Initialize() {
    if (m_initialized) return m_supported;
    m_initialized = true;

    m_supported = (ResolveApi() != nullptr);
    if (!m_supported) {
        LOG(L"TaskbarAppearance: SetWindowCompositionAttribute 不可用（系统过旧），任务栏透明已禁用");
        return false;
    }

    // 任务栏被系统重置（explorer 重启、自动隐藏滑入滑出、分辨率切换）时打脏标记。
    m_hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                             &TaskbarAppearance::TaskbarEventProc, 0, 0,
                             WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    LOG(L"TaskbarAppearance: 初始化完成，透明着色 API 可用");
    return true;
}

void TaskbarAppearance::Configure(bool enabled, int transparencyPercent, bool acrylic) {
    const int pct = std::clamp(transparencyPercent, 0, 100);
    if (m_enabled == enabled && m_transparency == pct && m_acrylic == acrylic) return;
    m_enabled = enabled;
    m_transparency = pct;
    m_acrylic = acrylic;
    Apply();
}

void TaskbarAppearance::ApplyToAllWindows(bool enabled, int transparencyPercent, bool acrylic) {
    HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (primary && OwnedByExplorer(primary)) {
        if (enabled) {
            ApplyAccentToWindow(primary, transparencyPercent, acrylic);
        } else {
            RestoreAccentOnWindow(primary);
        }
    }

    HWND secondary = nullptr;
    while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        if (!OwnedByExplorer(secondary)) continue;
        if (enabled) {
            ApplyAccentToWindow(secondary, transparencyPercent, acrylic);
        } else {
            RestoreAccentOnWindow(secondary);
        }
    }
}

void TaskbarAppearance::Apply() {
    if (!m_supported) return;

    if (m_enabled) {
        // 任务栏此刻不可见（被 TaskbarController 隐藏，或处于自动隐藏收起状态）：
        // 对一个看不见的窗口施加强色毫无意义，反而会和 explorer 的重建流程打架。
        HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (!primary || !IsWindowVisible(primary)) {
            m_pendingReapply = true;
            LOG(L"TaskbarAppearance: 任务栏当前不可见，推迟施加着色");
            return;
        }
    }

    ApplyToAllWindows(m_enabled, m_transparency, m_acrylic);
    m_pendingReapply = false;
    m_reapplyCooldown = 0.0f;
    if (m_enabled) m_everApplied = true;
    LOG(L"TaskbarAppearance: 施加着色 enabled=%d transparency=%d%% acrylic=%d", m_enabled ? 1 : 0,
        m_transparency, m_acrylic ? 1 : 0);
}

void TaskbarAppearance::Restore() {
    m_enabled = false;
    // 从没成功施加过就不要发任何消息：新起的任务栏是干净的，多此一举只会增加风险。
    if (!m_supported || !m_everApplied) return;
    ApplyToAllWindows(false, m_transparency, m_acrylic);
    m_everApplied = false;
}

void TaskbarAppearance::HandleExplorerRestart() {
    if (!m_supported) return;
    g_taskbarDirty.store(false);
    m_pendingReapply = false;
    m_reapplyCooldown = 0.0f;
    // explorer 重建后任务栏是全新窗口，只有「需要着色」时才主动施加；
    // 关闭状态什么都不做 —— 否则每次崩溃重启都会继续往新任务栏发消息，形成崩溃自循环。
    if (!m_enabled) {
        m_everApplied = false;
        return;
    }
    ApplyToAllWindows(true, m_transparency, m_acrylic);
    m_everApplied = true;
}

void TaskbarAppearance::Tick(float dt, bool systemTaskbarHidden) {
    if (!m_supported) return;
    if (m_reapplyCooldown > 0.0f) m_reapplyCooldown = std::max(0.0f, m_reapplyCooldown - dt);

    if (systemTaskbarHidden) {
        // 任务栏被 TaskbarController 藏起来了，不做任何着色动作，避免与恢复流程打架。
        g_taskbarDirty.store(false);
        return;
    }
    if (!m_enabled) return;
    if (!m_pendingReapply && !g_taskbarDirty.exchange(false)) return;
    if (m_reapplyCooldown > 0.0f) {
        m_pendingReapply = true;
        return;
    }
    m_pendingReapply = false;
    ApplyToAllWindows(true, m_transparency, m_acrylic);
    m_everApplied = true;
    m_reapplyCooldown = 0.6f;  // 自动隐藏滑入滑出会高频触发，节流避免闪烁
}

void CALLBACK TaskbarAppearance::TaskbarEventProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject,
                                                  LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (!IsTaskbarClass(hwnd)) return;
    g_taskbarDirty.store(true);
}
