#include "pch.h"

#include "core/Log.h"
#include "shell/TaskbarAppearance.h"

// ═══════════════════════════════════════════════════════════════════════════
// Win10 原生「透明效果」
//
// 只改 HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize\
// EnableTransparency，然后广播 WM_SETTINGCHANGE("ImmersiveColorSet")，
// 让 explorer 按它自己的逻辑重绘任务栏。全程不碰任何任务栏窗口句柄，
// 因此不存在 SetWindowCompositionAttribute 那类「把 explorer 打崩」的风险。
// ═══════════════════════════════════════════════════════════════════════════

namespace {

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

// 返回 true = 操作成功；changed 表示值真的变了（变了才需要广播）。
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
        // 必须带超时：HWND_BROADCAST 会同步等待每个顶层窗口，只要有一个卡住
        // 就会把我们的 UI 线程一起拖死。
        DWORD_PTR unused = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                            reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 1200, &unused);
    }
    return ok;
}

}  // namespace

TaskbarAppearance::~TaskbarAppearance() = default;

bool TaskbarAppearance::Initialize() {
    if (m_initialized) return m_supported;
    m_initialized = true;
    // 这条路只依赖注册表，永远可用。
    m_supported = true;
    LOG(L"TaskbarAppearance: 初始化完成（仅系统原生透明效果）");
    return m_supported;
}

void TaskbarAppearance::Configure(bool enabled) {
    if (m_supported && m_initialized && m_enabled == enabled && m_nativeTouched) return;
    m_enabled = enabled;
    if (!m_supported) return;

    if (!enabled) {
        // 只在我们确实改过系统设置的前提下恢复默认（开启），
        // 否则什么都不写 —— 绝不能让「Dock 没开透明」变成「把用户的系统透明关掉」。
        if (m_nativeTouched) {
            bool changed = false;
            WriteNativeTransparency(true, changed);
            m_nativeTouched = false;
            LOG(L"TaskbarAppearance: 关闭并恢复系统默认透明效果(changed=%d)", changed ? 1 : 0);
        }
        return;
    }

    bool changed = false;
    const bool ok = WriteNativeTransparency(true, changed);
    if (changed) m_nativeTouched = true;
    LOG(L"TaskbarAppearance: 系统原生透明效果 changed=%d ok=%d", changed ? 1 : 0, ok ? 1 : 0);
}

void TaskbarAppearance::Restore() {
    // 安全路径写的是用户自己的系统偏好，退出时不动它。
    m_nativeTouched = false;
}

void TaskbarAppearance::HardRestore() {
    m_enabled = false;
    bool changed = false;
    WriteNativeTransparency(true, changed);
    m_nativeTouched = false;
    LOG(L"TaskbarAppearance: 已恢复任务栏默认外观(changed=%d)", changed ? 1 : 0);
}
