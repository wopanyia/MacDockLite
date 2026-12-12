#pragma once

#include <string>

// 控制中心背后的真实系统控制能力（音量 / 亮度 / 无线开关 / 系统设置入口）。
// 所有能力都做了可用性探测：拿不到的项在 UI 上置灰并退回「打开系统设置页」。
namespace SystemControls {

// ---- 音量（WASAPI 默认播放设备主音量，真实可调） ----
struct VolumeState {
    bool available = false;
    float level = 1.0f;  // 0..1
    bool muted = false;
};
bool QueryVolume(VolumeState& out);
bool SetVolumeLevel(float level01);
bool SetVolumeMuted(bool muted);

// ---- 亮度（WMI WmiMonitorBrightness，笔记本内置屏可用；外接台显一般不可用） ----
bool BrightnessAvailable();
int BrightnessPercent();  // -1 = 读不到
bool SetBrightnessPercent(int percent);

// ---- 无线开关（WinRT Windows.Devices.Radios） ----
enum class RadioKind { Wifi, Bluetooth };
// 探测无线控制是否可用（未打包桌面应用在部分系统上会被拒绝，此时返回 false）。
bool RadioControlAvailable();
// 读当前开关状态；返回 false 表示读不到。
bool QueryRadio(RadioKind kind, bool& enabled);
// 设置开关；返回 false 表示失败（调用方应退回打开系统设置页）。
bool SetRadio(RadioKind kind, bool enabled);

// ---- 深色模式（HKCU Personalize\AppsUseLightTheme，写注册表后广播 ImmersiveColorSet） ----
bool QueryDarkMode();           // 当前是否为深色主题
bool SetDarkMode(bool dark);    // 切换并广播给所有应用

// ---- 系统设置快捷入口（不依赖第三方协议处理程序，均使用 ms-settings: 官方 URI） ----
void OpenWifiSettings();
void OpenBluetoothSettings();
void OpenNightLightSettings();
void OpenDisplaySettings();
void OpenSoundSettings();
void OpenFocusAssistSettings();
void OpenTaskbarSettings();

// ---- 退出清理：释放缓存的 WMI COM 对象（必须在 CoUninitialize 之前调用） ----
void Shutdown();

}  // namespace SystemControls
