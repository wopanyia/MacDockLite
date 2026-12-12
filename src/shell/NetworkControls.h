#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Wi-Fi 网络与蓝牙设备。移植自 Lume 的 control_center/network_controls。
// 所有调用都可能阻塞（WLAN 扫描、WinRT 枚举、配对），必须在后台线程执行。
namespace NetworkControls {

struct Network {
    std::wstring ssid;
    int signal = 0;                                            // 0-100
    bool secured = false, connected = false, known = false;    // known：已保存过配置
};
std::vector<Network> Networks();
// 请网卡重新扫描；结果要几秒后才会反映到 Networks()。
void ScanNetworks();

enum class ConnectResult { Started, NeedsPassword, Unsupported, Failed };
// 已知网络直接用保存的配置连接；开放网络、或带密码的 WPA2/WPA3 个人网络会新建一份
// 用户级配置。
ConnectResult Connect(const std::wstring& ssid, const std::wstring& password);
bool Disconnect();
// 成功连上 `ssid` 时返回 true；新建配置失败会被删掉，避免把错密码记住。
bool ConnectedTo(const std::wstring& ssid);
void ForgetCreatedProfile(const std::wstring& ssid);

struct Device {
    std::wstring name;
    bool connected = false;
    std::wstring id;
    bool paired = false;
};
std::vector<Device> PairedDevices();
std::vector<Device> BluetoothDevices();
bool PairDevice(const std::wstring& id);

}  // namespace NetworkControls
