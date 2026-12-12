#include "pch.h"

#include <chrono>

#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wbemidl.h>

#include <comdef.h>
#include <winrt/Windows.Devices.Radios.h>

#include "core/Log.h"
#include "shell/Launcher.h"
#include "shell/SystemControls.h"

namespace {

// ---------------- 音量（WASAPI） ----------------

winrt::com_ptr<IAudioEndpointVolume> AcquireEndpointVolume() {
    winrt::com_ptr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(enumerator.put()))) ||
        !enumerator) {
        return nullptr;
    }
    winrt::com_ptr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.put())) || !device) {
        return nullptr;
    }
    winrt::com_ptr<IAudioEndpointVolume> volume;
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, volume.put_void())) ||
        !volume) {
        return nullptr;
    }
    return volume;
}

// ---------------- 亮度（WMI，ROOT\WMI 命名空间） ----------------

// 文件级缓存（而不是函数内 static）：函数内 static 会在进程退出阶段才析构，
// 那时 COM 早已 CoUninitialize，Release 会踩空 → 退出时 0xC0000005。
// 由 SystemControls::Shutdown() 在 App 退出前主动释放。
winrt::com_ptr<IWbemLocator> g_wbemLocator;
winrt::com_ptr<IWbemServices> g_wbemServices;

}  // namespace

namespace SystemControls {
void Shutdown() {
    g_wbemServices = nullptr;
    g_wbemLocator = nullptr;
}
}  // namespace SystemControls

namespace {

winrt::com_ptr<IWbemServices> AcquireWmiServices() {
    if (!g_wbemServices) {
        if (!g_wbemLocator) {
            if (FAILED(CoCreateInstance(__uuidof(WbemLocator), nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(g_wbemLocator.put()))) ||
                !g_wbemLocator) {
                return nullptr;
            }
        }
        _bstr_t ns(L"ROOT\\WMI");
        if (FAILED(g_wbemLocator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr,
                                               g_wbemServices.put())) ||
            !g_wbemServices) {
            return nullptr;
        }
        CoSetProxyBlanket(g_wbemServices.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                          RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    }
    return g_wbemServices;
}

bool QueryCurrentBrightness(int& percent) {
    auto services = AcquireWmiServices();
    if (!services) return false;

    _bstr_t wql(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    _bstr_t lang(L"WQL");
    winrt::com_ptr<IEnumWbemClassObject> enumerator;
    if (FAILED(services->ExecQuery(lang, wql,
                                   WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
                                   enumerator.put())) ||
        !enumerator) {
        return false;
    }

    winrt::com_ptr<IWbemClassObject> row;
    ULONG returned = 0;
    if (enumerator->Next(0, 1, row.put(), &returned) != S_OK || !returned || !row) return false;

    _variant_t value;
    if (FAILED(row->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr)) || value.vt != VT_I4) {
        return false;
    }
    percent = std::clamp(static_cast<int>(value.lVal), 0, 100);
    return true;
}

}  // namespace

bool SystemControls::QueryVolume(VolumeState& out) {
    out = {};
    auto volume = AcquireEndpointVolume();
    if (!volume) return false;

    float level = 1.0f;
    BOOL muted = FALSE;
    if (FAILED(volume->GetMasterVolumeLevelScalar(&level))) return false;
    volume->GetMute(&muted);
    out.available = true;
    out.level = std::clamp(level, 0.0f, 1.0f);
    out.muted = (muted != FALSE);
    return true;
}

bool SystemControls::SetVolumeLevel(float level01) {
    auto volume = AcquireEndpointVolume();
    if (!volume) return false;
    const float clamped = std::clamp(level01, 0.0f, 1.0f);
    const bool ok = SUCCEEDED(volume->SetMasterVolumeLevelScalar(clamped, nullptr));
    // 拖动音量条时若处于静音，顺手解除静音（macOS 行为一致）。
    if (ok && clamped > 0.01f) volume->SetMute(FALSE, nullptr);
    return ok;
}

bool SystemControls::SetVolumeMuted(bool muted) {
    auto volume = AcquireEndpointVolume();
    if (!volume) return false;
    return SUCCEEDED(volume->SetMute(muted ? TRUE : FALSE, nullptr));
}

bool SystemControls::BrightnessAvailable() {
    static const bool available = []() {
        int pct = 0;
        return QueryCurrentBrightness(pct);
    }();
    return available;
}

int SystemControls::BrightnessPercent() {
    int pct = -1;
    return QueryCurrentBrightness(pct) ? pct : -1;
}

bool SystemControls::SetBrightnessPercent(int percent) {
    auto services = AcquireWmiServices();
    if (!services) return false;

    _bstr_t wql(L"SELECT * FROM WmiMonitorBrightnessMethods");
    _bstr_t lang(L"WQL");
    winrt::com_ptr<IEnumWbemClassObject> enumerator;
    if (FAILED(services->ExecQuery(lang, wql,
                                   WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
                                   enumerator.put())) ||
        !enumerator) {
        return false;
    }

    winrt::com_ptr<IWbemClassObject> methodClass;
    ULONG returned = 0;
    const HRESULT nextHr = enumerator->Next(WBEM_INFINITE, 1, methodClass.put(), &returned);
    if (FAILED(nextHr) || !returned || !methodClass) return false;

    // ExecMethod 必须指定调用哪个实例，实例路径从 WMI 对象的 __PATH 系统属性取。
    VARIANT pathVar;
    VariantInit(&pathVar);
    BSTR objectPath = nullptr;
    if (SUCCEEDED(methodClass->Get(L"__PATH", 0, &pathVar, nullptr, nullptr)) && pathVar.vt == VT_BSTR) {
        objectPath = SysAllocString(pathVar.bstrVal);
    }
    VariantClear(&pathVar);
    if (!objectPath) return false;

    winrt::com_ptr<IWbemClassObject> inSignature;
    if (FAILED(methodClass->GetMethod(L"WmiSetBrightness", 0, inSignature.put(), nullptr)) ||
        !inSignature) {
        SysFreeString(objectPath);
        return false;
    }
    winrt::com_ptr<IWbemClassObject> inParams;
    if (FAILED(inSignature->SpawnInstance(0, inParams.put())) || !inParams) {
        SysFreeString(objectPath);
        return false;
    }

    _variant_t timeout(static_cast<long>(0));
    _variant_t brightness(static_cast<long>(std::clamp(percent, 0, 100)));
    inParams->Put(L"Timeout", 0, &timeout, 0);
    inParams->Put(L"Brightness", 0, &brightness, 0);

    // 方法必须由 IWbemServices::ExecMethod 执行（IWbemClassObject 只描述类，没有 ExecMethod）。
    BSTR methodName = SysAllocString(L"WmiSetBrightness");
    const HRESULT hr = services->ExecMethod(objectPath, methodName, 0, nullptr, inParams.get(), nullptr,
                                            nullptr);
    SysFreeString(methodName);
    SysFreeString(objectPath);
    if (FAILED(hr)) {
        LOG(L"SystemControls: WmiSetBrightness 失败 hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

// ---------------- 无线开关 ----------------
namespace wr = winrt::Windows::Devices::Radios;

namespace {

wr::RadioKind ToWinRtKind(SystemControls::RadioKind kind) {
    return kind == SystemControls::RadioKind::Wifi ? wr::RadioKind::WiFi : wr::RadioKind::Bluetooth;
}

// 缓存一次枚举结果太脆弱（用户可能热插拔蓝牙适配器），这里每次现查，代价约 10~30ms。
// 关键：无线服务偶发挂起，必须带超时，否则会把 UI 线程卡死在 .get() 上。
std::vector<wr::Radio> GetRadios() {
    try {
        auto op = wr::Radio::GetRadiosAsync();
        if (op.wait_for(std::chrono::milliseconds(1500)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
            static bool loggedTimeout = false;
            if (!loggedTimeout) {
                LOG(L"SystemControls: Radio 枚举超时（1.5s），退回系统设置入口");
                loggedTimeout = true;
            }
            return {};
        }
        auto list = op.GetResults();
        std::vector<wr::Radio> out;
        out.reserve(list.Size());
        for (const auto& r : list) out.push_back(r);
        return out;
    } catch (const winrt::hresult_error& e) {
        static bool logged = false;
        if (!logged) {
            LOG(L"SystemControls: Radio API 不可用 hr=0x%08X，控制中心将退回系统设置入口",
                static_cast<unsigned>(e.code().value));
            logged = true;
        }
        return {};
    }
}

}  // namespace

bool SystemControls::RadioControlAvailable() {
    static const bool available = []() { return !GetRadios().empty(); }();
    return available;
}

bool SystemControls::QueryRadio(RadioKind kind, bool& enabled) {
    const auto radios = GetRadios();
    for (const auto& radio : radios) {
        if (radio.Kind() == ToWinRtKind(kind)) {
            enabled = (radio.State() == wr::RadioState::On);
            return true;
        }
    }
    return false;
}

bool SystemControls::SetRadio(RadioKind kind, bool enabled) {
    const auto radios = GetRadios();
    for (const auto& radio : radios) {
        if (radio.Kind() != ToWinRtKind(kind)) continue;
        try {
            auto op = radio.SetStateAsync(enabled ? wr::RadioState::On : wr::RadioState::Off);
            if (op.wait_for(std::chrono::milliseconds(2500)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
                LOG(L"SystemControls: 无线开关切换超时");
                return false;
            }
            op.GetResults();
            return true;
        } catch (const winrt::hresult_error& e) {
            LOG(L"SystemControls: 切换无线开关失败 hr=0x%08X", static_cast<unsigned>(e.code().value));
            return false;
        }
    }
    return false;
}

// ---------------- 深色模式 ----------------
namespace {

constexpr wchar_t kPersonalizeKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

}  // namespace

bool SystemControls::QueryDarkMode() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kPersonalizeKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return true;  // 读不到时按深色处理（本套 UI 默认深色）
    }
    DWORD light = 1;
    DWORD size = sizeof(light);
    DWORD type = REG_DWORD;
    const LONG rc = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                     reinterpret_cast<LPBYTE>(&light), &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return true;  // 读不到时按深色处理（本套 UI 默认深色）
    return light == 0;
}

bool SystemControls::SetDarkMode(bool dark) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kPersonalizeKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD light = dark ? 0 : 1;
    const LONG rc1 = RegSetValueExW(key, L"AppsUseLightTheme", 0, REG_DWORD,
                                    reinterpret_cast<const BYTE*>(&light), sizeof(light));
    // 任务栏/开始菜单跟随的系统主题也一并切换，避免只改一半。
    const LONG rc2 = RegSetValueExW(key, L"SystemUsesLightTheme", 0, REG_DWORD,
                                    reinterpret_cast<const BYTE*>(&light), sizeof(light));
    RegCloseKey(key);
    if (rc1 != ERROR_SUCCESS) return false;
    (void)rc2;

    DWORD_PTR unused = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                        SMTO_ABORTIFHUNG, 300, &unused);
    LOG(L"SystemControls: 深色模式 -> %d", dark ? 1 : 0);
    return true;
}

// ---------------- 系统设置入口 ----------------
void SystemControls::OpenWifiSettings() {
    if (!Launcher::Launch(L"ms-availablenetworks:")) Launcher::Launch(L"ms-settings:network-wifi");
}
void SystemControls::OpenBluetoothSettings() { Launcher::Launch(L"ms-settings:bluetooth"); }
void SystemControls::OpenNightLightSettings() { Launcher::Launch(L"ms-settings:nightlight"); }
void SystemControls::OpenDisplaySettings() { Launcher::Launch(L"ms-settings:display"); }
void SystemControls::OpenSoundSettings() { Launcher::Launch(L"ms-settings:sound"); }
void SystemControls::OpenFocusAssistSettings() { Launcher::Launch(L"ms-settings:quiethours"); }
void SystemControls::OpenTaskbarSettings() { Launcher::Launch(L"ms-settings:taskbar"); }
