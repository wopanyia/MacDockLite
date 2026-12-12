#include "pch.h"

#include <chrono>

#include <ws2ipdef.h>
#include <iptypes.h>
#include <iphlpapi.h>
#include <wlanapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <uiautomation.h>
#include <wbemidl.h>

#include <comdef.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>

#include "core/Log.h"
#include "shell/Launcher.h"
#include "shell/SystemControls.h"

// 本文件里的系统调用大多是阻塞的（DDC/CI、WinRT 异步、WMI），
// 全部由控制中心的后台线程调用，绝不能在 UI 线程直接跑。

namespace {

using winrt::com_ptr;
namespace Radios = winrt::Windows::Devices::Radios;
namespace Operators = winrt::Windows::Networking::NetworkOperators;
namespace Connectivity = winrt::Windows::Networking::Connectivity;

// ---------------- 无线开关 ----------------

// 无线服务偶发挂起，全部异步调用都带超时，否则后台线程会被永久卡住。
template <typename TOp>
bool WaitFor(TOp& op, std::chrono::milliseconds limit) {
    return op.wait_for(limit) == winrt::Windows::Foundation::AsyncStatus::Completed;
}

std::vector<Radios::Radio> AllRadios() {
    std::vector<Radios::Radio> out;
    try {
        auto op = Radios::Radio::GetRadiosAsync();
        if (!WaitFor(op, std::chrono::milliseconds(1500))) return out;
        for (const auto& radio : op.GetResults()) out.push_back(radio);
    } catch (const winrt::hresult_error& e) {
        static bool logged = false;
        if (!logged) {
            LOG(L"SystemControls: Radio API 不可用 hr=0x%08X，控制中心将退回系统设置入口",
                static_cast<unsigned>(e.code().value));
            logged = true;
        }
    } catch (...) {
    }
    return out;
}

bool IsWireless(Radios::RadioKind kind) {
    return kind == Radios::RadioKind::WiFi || kind == Radios::RadioKind::Bluetooth ||
           kind == Radios::RadioKind::MobileBroadband;
}

bool SetRadioState(Radios::Radio& radio, bool on) {
    try {
        auto op = radio.SetStateAsync(on ? Radios::RadioState::On : Radios::RadioState::Off);
        if (!WaitFor(op, std::chrono::milliseconds(2500))) {
            LOG(L"SystemControls: 无线开关切换超时");
            return false;
        }
        return op.GetResults() == Radios::RadioAccessStatus::Allowed;
    } catch (...) {
        return false;
    }
}

// 「飞行模式」关掉的无线，关飞行模式时按名字恢复。
std::mutex g_airplaneMutex;
std::set<std::wstring> g_airplaneRestore;

// ---------------- Wi-Fi 当前网络 ----------------

void ReadWifi(SystemControls::State& state) {
    HANDLE handle = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS || !handle) return;

    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems && state.ssid.empty(); ++i) {
            if (list->InterfaceInfo[i].isState != wlan_interface_state_connected) continue;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES attributes = nullptr;
            if (WlanQueryInterface(handle, &list->InterfaceInfo[i].InterfaceGuid,
                                   wlan_intf_opcode_current_connection, nullptr, &size,
                                   reinterpret_cast<void**>(&attributes), nullptr) != ERROR_SUCCESS ||
                !attributes) {
                continue;
            }
            const auto& ssid = attributes->wlanAssociationAttributes.dot11Ssid;
            const std::string bytes(reinterpret_cast<const char*>(ssid.ucSSID),
                                    std::min<ULONG>(ssid.uSSIDLength, 32));
            const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(),
                                                   static_cast<int>(bytes.size()), nullptr, 0);
            std::wstring name(static_cast<std::size_t>(std::max(length, 0)), L'\0');
            if (length > 0) {
                MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()),
                                    name.data(), length);
            }
            state.ssid = std::move(name);
            state.signal = static_cast<int>(attributes->wlanAssociationAttributes.wlanSignalQuality);
            WlanFreeMemory(attributes);
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(handle, nullptr);
}

void ReadAdapters(SystemControls::State& state) {
    ULONG bytes = 16 * 1024;
    std::vector<unsigned char> buffer(bytes);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto result = GetAdaptersAddresses(
            AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &bytes);
        if (result == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(bytes);
            continue;
        }
        if (result != NO_ERROR) return;
        state.wifiAdapter = false;
        for (auto* adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); adapter;
             adapter = adapter->Next) {
            if (adapter->IfType == IF_TYPE_IEEE80211) state.wifiAdapter = true;
            if (adapter->OperStatus == IfOperStatusUp && adapter->IfType == IF_TYPE_ETHERNET_CSMACD &&
                adapter->FirstUnicastAddress) {
                state.ethernet = true;
            }
        }
        return;
    }
}

// ---------------- 移动热点 ----------------

std::optional<Operators::NetworkOperatorTetheringManager> Tethering(std::wstring& reason) {
    try {
        const auto profile = Connectivity::NetworkInformation::GetInternetConnectionProfile();
        if (!profile) {
            reason = L"no-network";
            return std::nullopt;
        }
        const auto capability =
            Operators::NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(
                profile);
        if (capability != Operators::TetheringCapability::Enabled) {
            reason = capability == Operators::TetheringCapability::DisabledByGroupPolicy ? L"policy"
                     : capability ==
                             Operators::TetheringCapability::DisabledByHardwareLimitation
                         ? L"hardware"
                         : L"unsupported";
            return std::nullopt;
        }
        return Operators::NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
    } catch (...) {
        reason = L"unsupported";
        return std::nullopt;
    }
}

// ---------------- 音频 ----------------

// 未文档化但自 Win7 起稳定，是切换默认输出设备的唯一途径。
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
constexpr CLSID PolicyConfigClient{0x870af99c,
                                   0x171d,
                                   0x4f9e,
                                   {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

com_ptr<IMMDeviceEnumerator> AudioDevices() {
    com_ptr<IMMDeviceEnumerator> devices;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices.put()));
    return devices;
}

com_ptr<IAudioEndpointVolume> AudioEndpoint() {
    com_ptr<IAudioEndpointVolume> endpoint;
    com_ptr<IMMDevice> device;
    if (const auto devices = AudioDevices();
        devices && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put()))) {
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, endpoint.put_void());
    }
    return endpoint;
}

std::wstring DeviceId(IMMDevice* device) {
    LPWSTR id = nullptr;
    std::wstring out;
    if (SUCCEEDED(device->GetId(&id)) && id) out = id;
    CoTaskMemFree(id);
    return out;
}

void ReadAudio(SystemControls::State& state) {
    const auto devices = AudioDevices();
    if (!devices) return;

    com_ptr<IMMDevice> current;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, current.put()))) {
        state.output = DeviceId(current.get());
    }

    com_ptr<IMMDeviceCollection> all;
    UINT count = 0;
    if (SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, all.put())) &&
        SUCCEEDED(all->GetCount(&count))) {
        for (UINT i = 0; i < count && i < 32; ++i) {
            com_ptr<IMMDevice> device;
            com_ptr<IPropertyStore> properties;
            if (FAILED(all->Item(i, device.put())) ||
                FAILED(device->OpenPropertyStore(STGM_READ, properties.put()))) {
                continue;
            }
            PROPVARIANT name;
            PropVariantInit(&name);
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) &&
                name.vt == VT_LPWSTR && name.pwszVal) {
                state.outputs.push_back({DeviceId(device.get()), name.pwszVal});
            }
            PropVariantClear(&name);
        }
    }

    if (const auto endpoint = AudioEndpoint()) {
        float level = 0;
        BOOL muted = FALSE;
        if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level)) &&
            SUCCEEDED(endpoint->GetMute(&muted))) {
            state.audioAvailable = true;
            state.volume = static_cast<int>(std::lround(level * 100));
            state.muted = muted != FALSE;
        }
    }
}

// ---------------- 亮度 ----------------

struct DisplayInfo {
    std::wstring device, name;
    bool internal = false;
};

std::vector<DisplayInfo> ActiveDisplays() {
    std::vector<DisplayInfo> out;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) {
        return out;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount,
                           modes.data(), nullptr) != ERROR_SUCCESS) {
        return out;
    }
    paths.resize(pathCount);
    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                         path.sourceInfo.adapterId, path.sourceInfo.id};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target),
                         path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;

        DisplayInfo info;
        info.device = source.viewGdiDeviceName;
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS) {
            info.name = target.monitorFriendlyDeviceName;
        }
        const auto tech = path.targetInfo.outputTechnology;
        info.internal = tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                        tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                        tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
        if (info.name.empty()) {
            info.name = info.internal ? L"内置显示器"
                                      : info.device.substr(info.device.find_last_of(L'\\') + 1);
        }
        if (std::none_of(out.begin(), out.end(),
                         [&](const auto& d) { return d.device == info.device; })) {
            out.push_back(std::move(info));
        }
    }
    return out;
}

HMONITOR MonitorFor(const std::wstring& device) {
    struct Search {
        const std::wstring* device;
        HMONITOR found = nullptr;
    } search{&device};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(data);
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info) && *s.device == info.szDevice) {
                s.found = monitor;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// DDC/CI 走显示器线缆：外接屏。
template <typename F>
bool WithPhysical(const std::wstring& device, F&& use) {
    const auto monitor = MonitorFor(device);
    DWORD count = 0;
    if (!monitor || !GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || !count ||
        count > 8) {
        return false;
    }
    std::vector<PHYSICAL_MONITOR> physical(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, physical.data())) return false;
    const bool ok = use(physical[0].hPhysicalMonitor);
    DestroyPhysicalMonitors(count, physical.data());
    return ok;
}

std::optional<int> DdcRead(const std::wstring& device) {
    int percent = -1;
    WithPhysical(device, [&](HANDLE handle) {
        DWORD minimum = 0, current = 0, maximum = 0;
        if (!GetMonitorBrightness(handle, &minimum, &current, &maximum) || maximum <= minimum) {
            return false;
        }
        percent = static_cast<int>(std::lround(100.0 * (current - minimum) / (maximum - minimum)));
        return true;
    });
    return percent >= 0 ? std::optional<int>(percent) : std::nullopt;
}

bool DdcWrite(const std::wstring& device, int percent) {
    return WithPhysical(device, [&](HANDLE handle) {
        DWORD minimum = 0, current = 0, maximum = 0;
        if (!GetMonitorBrightness(handle, &minimum, &current, &maximum) || maximum <= minimum) {
            return false;
        }
        return SetMonitorBrightness(
                   handle,
                   minimum + static_cast<DWORD>(std::lround((maximum - minimum) * percent / 100.0))) !=
               FALSE;
    });
}

// WMI：笔记本 / 平板的内置屏。COM 对象做成文件级缓存并在 Shutdown 里主动释放，
// 否则进程退出阶段析构时 COM 已注销 → 0xC0000005。
com_ptr<IWbemLocator> g_wbemLocator;
com_ptr<IWbemServices> g_wbemServices;

com_ptr<IWbemServices> Wmi() {
    if (!g_wbemServices) {
        if (!g_wbemLocator) {
            CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(g_wbemLocator.put()));
        }
        if (!g_wbemLocator) return nullptr;
        _bstr_t space(L"ROOT\\WMI");
        if (FAILED(g_wbemLocator->ConnectServer(space, nullptr, nullptr, nullptr, 0, nullptr, nullptr,
                                                g_wbemServices.put())) ||
            !g_wbemServices) {
            return nullptr;
        }
        CoSetProxyBlanket(g_wbemServices.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                          RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    }
    return g_wbemServices;
}

std::optional<int> WmiRead() {
    const auto services = Wmi();
    if (!services) return std::nullopt;

    _bstr_t language(L"WQL");
    _bstr_t query(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    com_ptr<IEnumWbemClassObject> rows;
    if (FAILED(services->ExecQuery(language, query,
                                   WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
                                   rows.put())) ||
        !rows) {
        return std::nullopt;
    }
    com_ptr<IWbemClassObject> row;
    ULONG returned = 0;
    if (FAILED(rows->Next(2000, 1, row.put(), &returned)) || !returned || !row) return std::nullopt;

    VARIANT value;
    VariantInit(&value);
    std::optional<int> out;
    if (SUCCEEDED(row->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr)) &&
        (value.vt == VT_UI1 || value.vt == VT_I4)) {
        out = value.vt == VT_UI1 ? static_cast<int>(value.bVal) : static_cast<int>(value.lVal);
    }
    VariantClear(&value);
    return out;
}

bool WmiWrite(int percent) {
    const auto services = Wmi();
    if (!services) return false;

    _bstr_t language(L"WQL");
    _bstr_t query(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    com_ptr<IEnumWbemClassObject> rows;
    if (FAILED(services->ExecQuery(language, query,
                                   WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
                                   rows.put())) ||
        !rows) {
        return false;
    }
    com_ptr<IWbemClassObject> row;
    ULONG returned = 0;
    if (FAILED(rows->Next(2000, 1, row.put(), &returned)) || !returned || !row) return false;

    // ExecMethod 必须指定实例，实例路径从 __PATH 取。
    VARIANT path;
    VariantInit(&path);
    if (FAILED(row->Get(L"__PATH", 0, &path, nullptr, nullptr)) || path.vt != VT_BSTR) return false;

    com_ptr<IWbemClassObject> type, signature, input;
    _bstr_t className(L"WmiMonitorBrightnessMethods");
    _bstr_t method(L"WmiSetBrightness");
    bool ok = SUCCEEDED(services->GetObject(className, 0, nullptr, type.put(), nullptr)) && type &&
              SUCCEEDED(type->GetMethod(method, 0, signature.put(), nullptr)) && signature &&
              SUCCEEDED(signature->SpawnInstance(0, input.put())) && input;
    if (ok) {
        VARIANT timeout, level;
        VariantInit(&timeout);
        VariantInit(&level);
        timeout.vt = VT_I4;
        timeout.lVal = 0;
        level.vt = VT_UI1;
        level.bVal = static_cast<BYTE>(std::clamp(percent, 0, 100));
        ok = SUCCEEDED(input->Put(L"Timeout", 0, &timeout, 0)) &&
             SUCCEEDED(input->Put(L"Brightness", 0, &level, 0)) &&
             SUCCEEDED(services->ExecMethod(path.bstrVal, method, 0, nullptr, input.get(), nullptr,
                                           nullptr));
    }
    VariantClear(&path);
    return ok;
}

struct Adjustable {
    std::wstring device, name;
    bool wmi = false;
    int level = 0;
};
std::vector<Adjustable> g_adjustable;

void ReadBrightness() {
    g_adjustable.clear();
    bool wmiUsed = false;
    for (const auto& display : ActiveDisplays()) {
        if (display.internal && !wmiUsed) {
            if (const auto level = WmiRead()) {
                g_adjustable.push_back({display.device, display.name, true, *level});
                wmiUsed = true;
                continue;
            }
        }
        if (const auto level = DdcRead(display.device)) {
            g_adjustable.push_back({display.device, display.name, false, *level});
        }
    }
}

// ---------------- 通知区溢出面板 ----------------

HWND Win10Chevron() {
    const HWND notify =
        FindWindowExW(FindWindowW(L"Shell_TrayWnd", nullptr), nullptr, L"TrayNotifyWnd", nullptr);
    const HWND button = notify ? FindWindowExW(notify, nullptr, L"Button", nullptr) : nullptr;
    return button && (GetWindowLongPtrW(button, GWL_STYLE) & WS_VISIBLE) ? button : nullptr;
}

// Win11：溢出的箭头是最左侧的 SystemTray.NormalButton，且没有 Image 子元素。与语言无关。
com_ptr<IUIAutomationInvokePattern> Win11Chevron(HWND tray) {
    com_ptr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(automation.put()))) &&
        FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(automation.put())))) {
        return nullptr;
    }
    if (const auto limits = automation.try_as<IUIAutomation2>()) {
        limits->put_ConnectionTimeout(500);
        limits->put_TransactionTimeout(700);
    }
    const HWND bridge =
        FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
    VARIANT name;
    VariantInit(&name);
    name.vt = VT_BSTR;
    name.bstrVal = SysAllocString(L"SystemTray.NormalButton");
    com_ptr<IUIAutomationCondition> byClass, image;
    automation->CreatePropertyCondition(UIA_ClassNamePropertyId, name, byClass.put());
    VariantClear(&name);
    VARIANT type;
    VariantInit(&type);
    type.vt = VT_I4;
    type.lVal = UIA_ImageControlTypeId;
    automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, image.put());
    com_ptr<IUIAutomationCacheRequest> cache;
    if (!byClass || !image || FAILED(automation->CreateCacheRequest(cache.put())) || !cache ||
        FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId))) {
        return nullptr;
    }
    const auto started = GetTickCount64();
    for (HWND host : {bridge, tray}) {
        if (!host) continue;
        if (GetTickCount64() - started >= 700) break;
        com_ptr<IUIAutomationElement> root;
        com_ptr<IUIAutomationElementArray> buttons;
        int count = 0;
        if (FAILED(automation->ElementFromHandle(host, root.put())) || !root ||
            GetTickCount64() - started >= 700 ||
            FAILED(root->FindAllBuildCache(TreeScope_Descendants, byClass.get(), cache.get(),
                                           buttons.put())) ||
            !buttons || FAILED(buttons->get_Length(&count))) {
            continue;
        }
        std::vector<std::pair<LONG, com_ptr<IUIAutomationElement>>> candidates;
        for (int i = 0; i < count; ++i) {
            com_ptr<IUIAutomationElement> button;
            RECT bounds{};
            if (SUCCEEDED(buttons->GetElement(i, button.put())) && button &&
                SUCCEEDED(button->get_CachedBoundingRectangle(&bounds)) && !IsRectEmpty(&bounds)) {
                candidates.emplace_back(bounds.left, std::move(button));
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [left, button] : candidates) {
            if (GetTickCount64() - started >= 700) break;
            com_ptr<IUIAutomationElement> child;
            if (FAILED(button->FindFirst(TreeScope_Descendants, image.get(), child.put())) || child) {
                continue;
            }
            com_ptr<IUIAutomationInvokePattern> invoke;
            if (SUCCEEDED(button->GetCurrentPatternAs(UIA_InvokePatternId,
                                                      IID_PPV_ARGS(invoke.put()))) &&
                invoke) {
                return invoke;
            }
        }
    }
    return nullptr;
}

bool VisibleTrayWindow(HWND window) {
    if (!window || !IsWindowVisible(window) || IsIconic(window)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked) {
        return false;
    }
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) {
        COLORREF key = 0;
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(window, &key, &alpha, &flags) && (flags & LWA_ALPHA) &&
            !alpha) {
            return false;
        }
    }
    RECT bounds{}, intersection{};
    MONITORINFO monitor{sizeof(monitor)};
    return GetWindowRect(window, &bounds) &&
           GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
           IntersectRect(&intersection, &bounds, &monitor.rcMonitor) &&
           intersection.right - intersection.left > 8 &&
           intersection.bottom - intersection.top > 8;
}

HWND VisibleOverflow() {
    for (const auto* name : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
        const auto window = FindWindowW(name, nullptr);
        if (VisibleTrayWindow(window)) return window;
    }
    return nullptr;
}

// ---------------- 深色模式 ----------------

constexpr wchar_t kPersonalizeKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

}  // namespace

// ---------------- 对外接口 ----------------

SystemControls::State SystemControls::Read(const std::wstring& display, bool readBrightness) {
    State state;

    const auto radios = AllRadios();
    for (const auto& radio : radios) {
        const bool on = radio.State() == Radios::RadioState::On;
        if (radio.Kind() == Radios::RadioKind::WiFi && !state.wifi.available) {
            state.wifi = {true, on};
        }
        if (radio.Kind() == Radios::RadioKind::Bluetooth && !state.bluetooth.available) {
            state.bluetooth = {true, on};
        }
    }
    // 只要存在任何无线设备，就能推导「飞行模式」：全部关闭即为开启。
    for (const auto& radio : radios) {
        if (IsWireless(radio.Kind())) state.airplaneAvailable = true;
    }
    if (state.airplaneAvailable) {
        state.airplaneOn = true;
        for (const auto& radio : radios) {
            if (IsWireless(radio.Kind()) && radio.State() == Radios::RadioState::On) {
                state.airplaneOn = false;
            }
        }
    }

    if (state.wifi.on) ReadWifi(state);
    ReadAdapters(state);

    if (const auto manager = Tethering(state.hotspotReason)) {
        state.hotspotAvailable = true;
        try {
            state.hotspotOn =
                manager->TetheringOperationalState() == Operators::TetheringOperationalState::On;
        } catch (...) {
        }
    }

    ReadAudio(state);

    if (readBrightness) ReadBrightness();
    for (const auto& item : g_adjustable) state.displays.push_back({item.device, item.name});
    if (!g_adjustable.empty()) {
        const auto found =
            std::find_if(g_adjustable.begin(), g_adjustable.end(),
                         [&](const auto& a) { return a.device == display; });
        const auto& chosen = found != g_adjustable.end() ? *found : g_adjustable.front();
        state.brightnessAvailable = true;
        state.display = chosen.device;
        state.brightness = chosen.level;
    }

    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) && power.BatteryLifePercent != 255 &&
        !(power.BatteryFlag & 128)) {
        state.batteryAvailable = true;
        state.battery = power.BatteryLifePercent;
        state.charging = (power.BatteryFlag & BATTERY_FLAG_CHARGING) || power.ACLineStatus == 1;
    }

    // 每次只做很便宜的检查（任务栏窗口存在）。找溢出按钮要走 UIA，很慢，
    // 留到用户真的点击时再做，避免这一行晚出现。
    state.trayAvailable = FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr;
    return state;
}

bool SystemControls::SetRadio(bool wifi, bool on) {
    bool ok = false;
    for (auto& radio : AllRadios()) {
        if (radio.Kind() == (wifi ? Radios::RadioKind::WiFi : Radios::RadioKind::Bluetooth)) {
            ok = SetRadioState(radio, on) || ok;
        }
    }
    if (on) {
        std::lock_guard<std::mutex> lock(g_airplaneMutex);
        g_airplaneRestore.clear();
    }
    return ok;
}

bool SystemControls::SetAirplane(bool on) {
    bool ok = false;
    auto radios = AllRadios();
    if (on) {
        {
            std::lock_guard<std::mutex> lock(g_airplaneMutex);
            g_airplaneRestore.clear();
        }
        for (auto& radio : radios) {
            if (!IsWireless(radio.Kind())) continue;
            if (radio.State() == Radios::RadioState::On) {
                std::lock_guard<std::mutex> lock(g_airplaneMutex);
                g_airplaneRestore.insert(std::wstring(radio.Name()));
            }
            ok = SetRadioState(radio, false) || ok;
        }
    } else {
        std::set<std::wstring> restore;
        {
            std::lock_guard<std::mutex> lock(g_airplaneMutex);
            restore = g_airplaneRestore;
        }
        // 没记录就全开。
        for (auto& radio : radios) {
            if (!IsWireless(radio.Kind())) continue;
            if (!restore.empty() && !restore.count(std::wstring(radio.Name()))) continue;
            ok = SetRadioState(radio, true) || ok;
        }
        std::lock_guard<std::mutex> lock(g_airplaneMutex);
        g_airplaneRestore.clear();
    }
    return ok;
}

bool SystemControls::SetHotspot(bool on) {
    std::wstring reason;
    const auto manager = Tethering(reason);
    if (!manager) return false;
    try {
        const auto result =
            on ? manager->StartTetheringAsync().get() : manager->StopTetheringAsync().get();
        return result.Status() == Operators::TetheringOperationStatus::Success;
    } catch (...) {
        return false;
    }
}

bool SystemControls::SetVolume(int percent) {
    const auto endpoint = AudioEndpoint();
    return endpoint &&
           SUCCEEDED(endpoint->SetMasterVolumeLevelScalar(std::clamp(percent, 0, 100) / 100.0f,
                                                          nullptr)) &&
           (percent == 0 || SUCCEEDED(endpoint->SetMute(FALSE, nullptr)));
}

bool SystemControls::SetMute(bool muted) {
    const auto endpoint = AudioEndpoint();
    return endpoint && SUCCEEDED(endpoint->SetMute(muted ? TRUE : FALSE, nullptr));
}

bool SystemControls::SetOutput(const std::wstring& id) {
    State known;
    ReadAudio(known);
    if (std::none_of(known.outputs.begin(), known.outputs.end(),
                     [&](const auto& o) { return o.id == id; })) {
        return false;
    }
    com_ptr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(PolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig),
                                policy.put_void())) ||
        !policy) {
        return false;
    }
    bool ok = true;
    for (const auto role : {eConsole, eMultimedia, eCommunications}) {
        ok = SUCCEEDED(policy->SetDefaultEndpoint(id.c_str(), role)) && ok;
    }
    return ok;
}

bool SystemControls::SetBrightness(const std::wstring& display, int percent) {
    percent = std::clamp(percent, 0, 100);
    for (auto& item : g_adjustable) {
        if (item.device != display) continue;
        const bool ok = item.wmi ? WmiWrite(percent) : DdcWrite(display, percent);
        if (ok) item.level = percent;
        return ok;
    }
    return false;
}

bool SystemControls::OpenTrayOverflow(POINT anchor) {
    const auto started = GetTickCount64();
    const auto finish = [started](bool ok, const wchar_t* stage) {
        LOG(L"ControlCenter[tray]: %s %s (%llu ms)", stage, ok ? L"成功" : L"失败",
            static_cast<unsigned long long>(GetTickCount64() - started));
        return ok;
    };

    const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return finish(false, L"taskbar-missing");

    HWND overflow = VisibleOverflow();
    bool invoked = false;
    if (!overflow) {
        if (const HWND chevron = Win10Chevron()) {
            invoked = SendMessageTimeoutW(chevron, BM_CLICK, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr) !=
                      0;
        } else {
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE) {
                {
                    const auto invoke = Win11Chevron(tray);
                    invoked = invoke && SUCCEEDED(invoke->Invoke());
                }
                if (SUCCEEDED(apartment)) CoUninitialize();
            }
        }
        if (invoked) {
            const auto deadline = GetTickCount64() + 1200;
            while (!(overflow = VisibleOverflow()) && GetTickCount64() < deadline) Sleep(12);
        }
    }
    if (!overflow) {
        return finish(false, invoked ? L"tray-open-unconfirmed" : L"overflow-button-unavailable");
    }

    RECT bounds{};
    if (!GetWindowRect(overflow, &bounds)) return finish(false, L"overflow-bounds");
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    MONITORINFO monitor{sizeof(monitor)};
    if (width <= 0 || height <= 0 ||
        !GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) {
        return finish(false, L"overflow-monitor");
    }
    const auto& work = monitor.rcMonitor;
    const int left = std::clamp(static_cast<int>(anchor.x) - width / 2, static_cast<int>(work.left),
                                std::max(static_cast<int>(work.left),
                                         static_cast<int>(work.right) - width));
    const int top =
        std::clamp(static_cast<int>(anchor.y) - height, static_cast<int>(work.top),
                   std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));
    if (!SetWindowPos(overflow, HWND_TOPMOST, left, top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE)) {
        return finish(false, L"overflow-position");
    }
    SetForegroundWindow(overflow);
    return finish(VisibleTrayWindow(overflow), L"overflow-visible");
}

// ---------------- 旧接口（内部转发） ----------------

bool SystemControls::QueryVolume(VolumeState& out) {
    out = {};
    const auto endpoint = AudioEndpoint();
    if (!endpoint) return false;
    float level = 1.0f;
    BOOL muted = FALSE;
    if (FAILED(endpoint->GetMasterVolumeLevelScalar(&level))) return false;
    endpoint->GetMute(&muted);
    out.available = true;
    out.level = std::clamp(level, 0.0f, 1.0f);
    out.muted = muted != FALSE;
    return true;
}

bool SystemControls::SetVolumeLevel(float level01) { return SetVolume(static_cast<int>(std::lround(std::clamp(level01, 0.0f, 1.0f) * 100))); }

bool SystemControls::SetVolumeMuted(bool muted) { return SetMute(muted); }

bool SystemControls::BrightnessAvailable() {
    if (g_adjustable.empty()) ReadBrightness();
    return !g_adjustable.empty();
}

int SystemControls::BrightnessPercent() {
    if (g_adjustable.empty()) ReadBrightness();
    return g_adjustable.empty() ? -1 : g_adjustable.front().level;
}

bool SystemControls::SetBrightnessPercent(int percent) {
    if (g_adjustable.empty()) ReadBrightness();
    if (g_adjustable.empty()) return false;
    return SetBrightness(g_adjustable.front().device, percent);
}

bool SystemControls::RadioControlAvailable() { return !AllRadios().empty(); }

bool SystemControls::QueryRadio(RadioKind kind, bool& enabled) {
    const auto want = kind == RadioKind::Wifi ? Radios::RadioKind::WiFi : Radios::RadioKind::Bluetooth;
    for (const auto& radio : AllRadios()) {
        if (radio.Kind() == want) {
            enabled = radio.State() == Radios::RadioState::On;
            return true;
        }
    }
    return false;
}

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
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return true;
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
    // 任务栏 / 开始菜单跟随的系统主题一并切换，避免只改一半。
    RegSetValueExW(key, L"SystemUsesLightTheme", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&light), sizeof(light));
    RegCloseKey(key);
    if (rc1 != ERROR_SUCCESS) return false;

    DWORD_PTR unused = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 300,
                        &unused);
    LOG(L"SystemControls: 深色模式 -> %d", dark ? 1 : 0);
    return true;
}

bool SystemControls::QueryNightLight() {
    // 夜览没有公开的读写接口（状态存在 CloudStore 的加密 blob 里），一律按「未知」处理。
    return false;
}

bool SystemControls::SetNightLight(bool on) {
    // 夜览没有公开开关，只能打开设置页让用户自己拨。
    (void)on;
    Launcher::Launch(L"ms-settings:nightlight");
    return false;
}

void SystemControls::OpenWifiSettings() {
    if (!Launcher::Launch(L"ms-availablenetworks:")) Launcher::Launch(L"ms-settings:network-wifi");
}
void SystemControls::OpenBluetoothSettings() { Launcher::Launch(L"ms-settings:bluetooth"); }
void SystemControls::OpenNightLightSettings() { Launcher::Launch(L"ms-settings:nightlight"); }
void SystemControls::OpenDisplaySettings() { Launcher::Launch(L"ms-settings:display"); }
void SystemControls::OpenSoundSettings() { Launcher::Launch(L"ms-settings:sound"); }
void SystemControls::OpenFocusAssistSettings() { Launcher::Launch(L"ms-settings:quiethours"); }
void SystemControls::OpenTaskbarSettings() { Launcher::Launch(L"ms-settings:taskbar"); }
void SystemControls::OpenHotspotSettings() { Launcher::Launch(L"ms-settings:network-mobilehotspot"); }
void SystemControls::OpenAirplaneModeSettings() {
    Launcher::Launch(L"ms-settings:network-airplanemode");
}

void SystemControls::Shutdown() {
    g_wbemServices = nullptr;
    g_wbemLocator = nullptr;
    g_adjustable.clear();
}
