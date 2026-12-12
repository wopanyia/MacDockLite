#include "pch.h"

#include "core/Log.h"
#include "shell/TaskbarAppearance.h"

// ═══════════════════════════════════════════════════════════════════════════
// 任务栏透明：Lume 的 Classic 路径
//
// Lume 原实现（platform/windows/taskbar/taskbar_port.cpp）：
//     Accent accent{2, 2, 0, 0};                 // state / flags / gradient / anim
//     Attribute attribute{19, &accent, sizeof(accent)};
//     set(hwnd, &attribute);                      // hwnd = Shell_TrayWnd 顶层
// 也就是 ACCENT_ENABLE_TRANSPARENTGRADIENT + flag 2 + 渐变全透明，
// 与 TranslucentTB 用的是同一组参数，因此不会退化成「主题色平涂」。
//
// 本项目另外加了三条保险（历史上 Win10 19045 曾被着色打崩过 explorer）：
//   · 只对顶层任务栏窗口施加，绝不碰 TrayNotifyWnd/ReBarWindow32 等子窗口；
//   · 施加前记录原始 AccentPolicy，退出/关闭原样写回；
//   · 4 秒低频补偿 + explorer 重启熔断（60 秒内 2 次即自动停用）。
// ═══════════════════════════════════════════════════════════════════════════

namespace {

enum AccentState : int {
    kAccentDisabled = 0,
    kAccentEnableGradient = 1,
    kAccentEnableTransparentGradient = 2,
    kAccentEnableBlurBehind = 3,
    kAccentEnableAcrylicBlurBehind = 4,
};

struct AccentPolicy {
    int state = kAccentDisabled;
    unsigned int flags = 0;
    unsigned int color = 0;
    unsigned int animation = 0;
};

// ⚠ 这里必须是 3 个字段：hwnd 是 SetWindowCompositionAttribute 的第一个参数，
// 不属于这个结构体。早期版本误加了一个 hwnd 前置字段，导致 Attrib 实际读到
// 句柄的低 32 位 → 调用恒返回 FALSE（日志里 applied=0/1 就是这个原因）。
struct WinCompAttrData {
    int attribute = 0;
    void* data = nullptr;
    SIZE_T size = 0;
};

constexpr int kAttrAccentPolicy = 19;

using SetWcaFn = BOOL(WINAPI*)(HWND, WinCompAttrData*);
using GetWcaFn = BOOL(WINAPI*)(HWND, WinCompAttrData*);

SetWcaFn g_setWca = nullptr;
GetWcaFn g_getWca = nullptr;

bool ResolveFunctions() {
    if (g_setWca && g_getWca) return true;
    const HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return false;
    g_setWca = reinterpret_cast<SetWcaFn>(GetProcAddress(user32, "SetWindowCompositionAttribute"));
    g_getWca = reinterpret_cast<GetWcaFn>(GetProcAddress(user32, "GetWindowCompositionAttribute"));
    return g_setWca != nullptr;
}

bool IsTaskbarClass(HWND w) {
    wchar_t name[64]{};
    if (!GetClassNameW(w, name, 64)) return false;
    return wcscmp(name, L"Shell_TrayWnd") == 0 || wcscmp(name, L"Shell_SecondaryTrayWnd") == 0;
}

DWORD ShellPid() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &pid);
    return pid;
}

// 读出原始 AccentPolicy；Win10 上读取可能返回 ERROR_INVALID_PARAMETER，
// 此时以「全 0 = 未着色」作为还原基线（这正是未着色窗口的真实状态）。
void ReadOriginal(HWND w, TaskbarAppearance::Original& out) {
    out.hwnd = w;
    out.pid = 0;
    GetWindowThreadProcessId(w, &out.pid);
    out.state = kAccentDisabled;
    out.flags = 0;
    out.color = 0;
    out.animation = 0;
    if (!g_getWca) return;
    AccentPolicy accent{};
    WinCompAttrData data{kAttrAccentPolicy, &accent, sizeof(accent)};
    if (g_getWca(w, &data)) {
        out.state = accent.state;
        out.flags = accent.flags;
        out.color = accent.color;
        out.animation = accent.animation;
    }
}

bool WriteAccent(HWND w, const AccentPolicy& accent) {
    if (!g_setWca || !w || !IsWindow(w)) return false;
    WinCompAttrData data{kAttrAccentPolicy, const_cast<AccentPolicy*>(&accent), sizeof(accent)};
    return g_setWca(w, &data) != FALSE;
}

}  // namespace

TaskbarAppearance::~TaskbarAppearance() { RestoreAll(); }

bool TaskbarAppearance::Initialize() {
    if (m_initialized) return m_supported;
    m_initialized = true;
    m_supported = ResolveFunctions();
    LOG(L"TaskbarAppearance: 初始化完成（WCA=%d）", m_supported ? 1 : 0);
    return m_supported;
}

void TaskbarAppearance::RefreshTargets() {
    const DWORD pid = ShellPid();
    std::vector<HWND> found;
    struct Find {
        DWORD pid;
        std::vector<HWND>* out;
    } find{pid, &found};
    EnumWindows(
        [](HWND w, LPARAM data) -> BOOL {
            auto& f = *reinterpret_cast<Find*>(data);
            if (!IsTaskbarClass(w)) return TRUE;
            DWORD wpid = 0;
            GetWindowThreadProcessId(w, &wpid);
            // 归属校验：只认资源管理器自己的任务栏窗口，别人伪造同名类名的窗口一概不理。
            if (f.pid && wpid != f.pid) return TRUE;
            f.out->push_back(w);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&find));

    m_originals.clear();
    for (HWND w : found) {
        Original original;
        ReadOriginal(w, original);
        m_originals.push_back(original);
    }
    LOG(L"TaskbarAppearance: 枚举到 %zu 个任务栏窗口", m_originals.size());
}

void TaskbarAppearance::ApplyAll() {
    if (!m_enabled || m_circuitBroken) return;
    if (m_originals.empty()) RefreshTargets();
    // Lume 的经典参数：state=2(TRANSPARENTGRADIENT) / flags=2 / color=0 / anim=0
    const AccentPolicy accent{kAccentEnableTransparentGradient, 2u, 0u, 0u};
    int applied = 0;
    for (const auto& o : m_originals) {
        if (!IsWindow(o.hwnd)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(o.hwnd, &pid);
        if (o.pid && pid != o.pid) continue;  // 窗口已换成别人的，别碰
        bool ok = WriteAccent(o.hwnd, accent);
        if (!ok) {
            // 个别系统版本拒绝「透明渐变」，退一步用模糊（同样近乎全透，视觉可接受）。
            const AccentPolicy blur{kAccentEnableBlurBehind, 2u, 0u, 0u};
            ok = WriteAccent(o.hwnd, blur);
        }
        if (ok) ++applied;
    }
    if (applied != m_lastApplied) {
        m_lastApplied = applied;
        if (applied == 0) {
            LOG(L"TaskbarAppearance: 施加失败 applied=0/%zu（GetLastError=%lu）", m_originals.size(),
                GetLastError());
        } else {
            LOG(L"TaskbarAppearance: 施加透明着色 applied=%d/%zu", applied, m_originals.size());
        }
    }
}

void TaskbarAppearance::RestoreAll() {
    if (m_originals.empty()) return;
    int restored = 0;
    for (const auto& o : m_originals) {
        if (!IsWindow(o.hwnd)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(o.hwnd, &pid);
        if (o.pid && pid != o.pid) continue;
        const AccentPolicy accent{o.state, o.flags, o.color, o.animation};
        if (WriteAccent(o.hwnd, accent)) ++restored;
    }
    m_originals.clear();
    LOG(L"TaskbarAppearance: 还原任务栏着色 restored=%d", restored);
}

void TaskbarAppearance::Configure(bool enabled) {
    if (!m_supported || !m_initialized) return;
    if (m_circuitBroken) enabled = false;
    if (m_enabled == enabled && (enabled ? !m_originals.empty() : m_originals.empty())) return;

    if (!enabled) {
        m_enabled = false;
        if (!m_originals.empty()) RestoreAll();
        LOG(L"TaskbarAppearance: 关闭任务栏透明");
        return;
    }

    m_enabled = true;
    RefreshTargets();
    if (m_originals.size() > 4) {
        // 超过 4 个任务栏窗口属于异常环境，宁可不动手。
        LOG(L"TaskbarAppearance: 任务栏窗口数量异常(%zu)，跳过施加", m_originals.size());
        m_originals.clear();
        m_enabled = false;
        return;
    }
    ApplyAll();
}

void TaskbarAppearance::OnTaskbarCreated() {
    if (!m_supported || !m_enabled || m_circuitBroken) return;
    // explorer 重启后 HWND 全新，旧存档已失效（不能拿旧句柄去还原新窗口）。
    m_originals.clear();
    LOG(L"TaskbarAppearance: 检测到任务栏重建，重新枚举并施加");
    Configure(true);
    m_tickAccum = 0.0f;
}

void TaskbarAppearance::Tick(float dt) {
    if (!m_supported || !m_enabled || m_circuitBroken) return;
    m_tickAccum += dt;
    if (m_tickAccum < 4.0f) return;
    m_tickAccum = 0.0f;
    // 任务栏内部重绘（打开开始菜单、切换虚拟桌面）可能把 accent 抹掉，低频补一次。
    ApplyAll();
}

void TaskbarAppearance::Restore() {
    if (!m_originals.empty()) RestoreAll();
    m_enabled = false;
}

void TaskbarAppearance::HardRestore() {
    m_circuitBroken = false;
    m_enabled = false;
    if (!m_originals.empty()) RestoreAll();
    LOG(L"TaskbarAppearance: 已恢复任务栏默认外观");
}

bool TaskbarAppearance::NoteExplorerRestart() {
    if (m_circuitBroken) return true;
    const unsigned long long now = GetTickCount64();
    m_strikes = (m_lastStrikeTick != 0 && now - m_lastStrikeTick < 60000ULL) ? m_strikes + 1 : 1;
    m_lastStrikeTick = now;
    if (m_strikes < 2 || !m_enabled) return false;

    m_circuitBroken = true;
    LOG(L"TaskbarAppearance: [熔断] explorer 60 秒内重启 %d 次，立即还原并停用透明", m_strikes);
    RestoreAll();
    m_enabled = false;
    if (m_onCircuitBreak) m_onCircuitBreak();
    return true;
}
