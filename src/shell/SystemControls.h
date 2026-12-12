#pragma once

#include <optional>
#include <string>
#include <vector>

// 控制中心背后的真实系统能力。
//
// 这一层移植自 Lume 的 control_center/system_controls：所有读操作都返回一份完整快照，
// 每一项都自带 available 标记——读不到就置灰并给出原因，绝不「点了没反应」。
//
// 全部函数都是阻塞的（DDC/CI 读亮度可能要几百毫秒、WinRT 无线开关要等异步），
// 必须在后台线程里调用，且该线程要自己 CoInitialize。
namespace SystemControls {

struct Choice {
    std::wstring id;
    std::wstring name;
};

struct RadioState {
    bool available = false;
    bool on = false;
};

struct State {
    RadioState wifi;
    RadioState bluetooth;
    std::optional<bool> wifiAdapter;  // 枚举网卡失败时为 unknown
    std::wstring ssid;                // 已连接的 Wi-Fi 名称，未连接为空
    int signal = 0;                   // 0-100
    bool ethernet = false;            // 有线连接是否已连通

    // 移动热点；available=false 时 reason 说明原因（no-network / policy / hardware / unsupported）
    bool hotspotAvailable = false;
    bool hotspotOn = false;
    std::wstring hotspotReason;

    // 「飞行模式」= 全部无线关掉。Windows 没有公开的飞行模式开关，只能靠无线状态推导。
    bool airplaneAvailable = false;
    bool airplaneOn = false;

    bool audioAvailable = false;
    bool muted = false;
    int volume = 0;                   // 0-100
    std::wstring output;              // 默认播放设备 id
    std::vector<Choice> outputs;

    bool brightnessAvailable = false;
    int brightness = 0;               // 0-100
    std::wstring display;             // GDI 设备名，例如 \\.\DISPLAY1
    std::vector<Choice> displays;     // 只含真正能调亮度的显示器

    bool batteryAvailable = false;
    bool charging = false;
    int battery = 0;

    bool trayAvailable = false;       // 能否打开任务栏通知区溢出面板
};

// display：要读取亮度的显示器（空则取第一个可调的）。
// readBrightness=false 时沿用上次缓存（DDC/CI 读一次要几十到几百毫秒）。
State Read(const std::wstring& display, bool readBrightness);

bool SetRadio(bool wifi, bool on);
bool SetAirplane(bool on);
bool SetHotspot(bool on);
bool SetVolume(int percent);
bool SetMute(bool muted);
bool SetOutput(const std::wstring& id);
bool SetBrightness(const std::wstring& display, int percent);
// 打开任务栏的通知图标溢出面板，并把它的下边缘挪到 anchor（屏幕坐标，水平居中）。
bool OpenTrayOverflow(POINT anchor);

// ---- 以下为旧接口，右键菜单与宿主沿用，内部转发到上面的实现 ----
struct VolumeState {
    bool available = false;
    float level = 1.0f;  // 0..1
    bool muted = false;
};
bool QueryVolume(VolumeState& out);
bool SetVolumeLevel(float level01);
bool SetVolumeMuted(bool muted);
bool BrightnessAvailable();
int BrightnessPercent();  // -1 = 读不到
bool SetBrightnessPercent(int percent);

enum class RadioKind { Wifi, Bluetooth };
bool RadioControlAvailable();
bool QueryRadio(RadioKind kind, bool& enabled);

// ---- 深色模式（HKCU Personalize\AppsUseLightTheme，写注册表后广播 ImmersiveColorSet） ----
bool QueryDarkMode();
bool SetDarkMode(bool dark);
bool QueryNightLight();
bool SetNightLight(bool on);

// ---- 系统设置入口（全部走 ms-settings: 官方 URI） ----
void OpenWifiSettings();
void OpenBluetoothSettings();
void OpenNightLightSettings();
void OpenDisplaySettings();
void OpenSoundSettings();
void OpenFocusAssistSettings();
void OpenTaskbarSettings();
void OpenHotspotSettings();
void OpenAirplaneModeSettings();

// 释放缓存的 WMI/COM 对象（必须在 CoUninitialize 之前调用）。
void Shutdown();

}  // namespace SystemControls
