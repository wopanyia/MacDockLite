#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/Theme.h"
#include "shell/NetworkControls.h"
#include "shell/SystemControls.h"

class CompositionHost;
class GraphicsDevice;

// 控制中心页面。空字符串 = 主页；wifi / bluetooth = 详情页。
enum ControlCenterAction {
    kCcNone = 0,
    // 主页磁贴
    kCcToggleWifi,
    kCcToggleBluetooth,
    kCcToggleHotspot,
    kCcToggleAirplane,
    // 主页滑杆
    kCcSetVolume,
    kCcToggleMute,
    kCcSetBrightness,
    // 主页其它
    kCcOpenWifiPage,
    kCcOpenBluetoothPage,
    kCcCycleOutput,
    kCcCycleDisplay,
    kCcOpenTray,
    kCcOpenSettings,
    // 详情页
    kCcBack,
    kCcWifiScan,
    kCcWifiConnect,
    kCcWifiDisconnect,
    kCcWifiMoreSettings,
    kCcBluetoothPair,
    kCcBluetoothMoreSettings,
};

// 仿 macOS 控制中心（实现参考 Lume 的 control_center）：
// 2×2 磁贴（Wi-Fi / 蓝牙 / 移动热点 / 飞行模式）+ 音量与亮度滑杆 +
// 输出设备与显示器切换 + 系统托盘溢出入口，Wi-Fi 与蓝牙有独立详情页。
//
// 所有系统调用都在内部后台线程执行（DDC/CI、WLAN、WinRT 都会阻塞），
// 结果回到 UI 线程重绘，界面永远不会卡住。
class ControlCenterWindow {
public:
    ControlCenterWindow() = default;
    ControlCenterWindow(const ControlCenterWindow&) = delete;
    ControlCenterWindow& operator=(const ControlCenterWindow&) = delete;
    ~ControlCenterWindow();

    void Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx);
    void Show(int anchorScreenX, int anchorScreenY, const Theme& theme, float dpiScale);
    void Hide();
    bool IsVisible() const { return m_visible; }
    // 停止后台线程（必须在析构前、CoUninitialize 之前调用）。
    void Shutdown();

private:
    enum class HitKind { None, Tile, Slider, ListRow, Button };

    struct HitRect {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
        HitKind kind = HitKind::None;
        int action = 0;
        bool enabled = true;
        int index = -1;         // 列表行 / 选择项索引
        bool toggle = false;    // 滑杆是否表示「开」
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // ---- 后台任务 ----
    void StartWorker();
    void StopWorker();
    void WorkerLoop();
    void PostJob(std::function<void()> job);
    // 请求刷新（refreshBrightness=true 会重新读 DDC/CI，比较慢）。
    void RequestRefresh(bool refreshBrightness);
    void RequestNetworks(bool rescan);
    void RequestDevices();

    // ---- 布局与绘制 ----
    void Layout();
    void RebuildBackdropBrush();
    void RedrawShadow();
    void RedrawContent();
    void RedrawHome(ID2D1DeviceContext* ctx, float s);
    void RedrawDetails(ID2D1DeviceContext* ctx, float s);
    void DrawGlyph(ID2D1DeviceContext* ctx, ID2D1Brush* brush, int action, float cx, float cy,
                   float size);

    int HitTest(float dipX, float dipY) const;
    void ActivateHit(int index);
    void ApplySlider(int index, float dipX);

    void ChangePage(int page);
    void OpenPasswordPrompt(const std::wstring& ssid);

    // ---- 成员 ----
    HINSTANCE m_hInst = nullptr;
    CompositionHost* m_host = nullptr;
    GraphicsDevice* m_gfx = nullptr;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    wuc::SpriteVisual m_shadow{nullptr};
    wuc::ContainerVisual m_plate{nullptr};
    wuc::CompositionRoundedRectangleGeometry m_clipGeometry{nullptr};
    wuc::SpriteVisual m_backdrop{nullptr};
    wuc::SpriteVisual m_tint{nullptr};
    wuc::CompositionColorBrush m_tintBrush{nullptr};
    wuc::SpriteVisual m_content{nullptr};

    wuc::CompositionBackdropBrush m_hostBackdrop{nullptr};
    wuc::CompositionDrawingSurface m_shadowSurface{nullptr};
    wuc::CompositionDrawingSurface m_contentSurface{nullptr};
    winrt::com_ptr<IDWriteTextFormat> m_titleFormat;
    winrt::com_ptr<IDWriteTextFormat> m_bodyFormat;
    winrt::com_ptr<IDWriteTextFormat> m_smallFormat;
    winrt::com_ptr<IDWriteTextFormat> m_glyphFormat;

    bool m_backdropSupported = false;
    bool m_visible = false;
    Theme m_theme{};
    float m_dpiScale = 1.0f;
    float m_shadowPadDip = 14.0f;
    int m_anchorX = 0;
    int m_anchorY = 0;

    std::vector<HitRect> m_hits;
    int m_hoverIndex = -1;
    int m_pressedIndex = -1;
    int m_draggingSlider = -1;

    // 页面与滚动
    int m_page = 0;  // 0 主页，1 Wi-Fi，2 蓝牙
    int m_scroll = 0;

    // 共享状态（worker 写、UI 读，全部在 m_dataMtx 下）
    mutable std::mutex m_dataMtx;
    SystemControls::State m_sys{};
    std::vector<NetworkControls::Network> m_networks;
    std::vector<NetworkControls::Device> m_devices;
    bool m_sysFresh = false;
    bool m_networksFresh = false;
    bool m_devicesFresh = false;
    bool m_loading = false;
    std::wstring m_selectedDisplay;
    std::wstring m_connectSsid;      // 正在连接的网络
    int m_connectStatus = 0;         // 0 无 1 连接中 2 失败 3 需在系统设置中连接
    bool m_scanRequested = false;
    std::wstring m_pendingPasswordSsid;  // 密码窗口对应的 SSID

    // 密码输入小窗
    HWND m_pwdHwnd = nullptr;
    HWND m_pwdEdit = nullptr;

    // 后台线程
    std::thread m_thread;
    std::mutex m_jobMtx;
    std::condition_variable m_jobCv;
    std::deque<std::function<void()>> m_jobs;
    std::atomic<bool> m_stop{false};
    bool m_workerRunning = false;
};
