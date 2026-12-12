#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/Theme.h"
#include "shell/AppScanner.h"
#include "shell/IconExtractor.h"

class CompositionHost;
class GraphicsDevice;

// 仿 macOS 启动台 —— 版式移植自 Lume Desktop 的 launchpad_window：
//   • 屏幕中央偏上的圆角玻璃面板（默认 900 x 540，圆角 32），不是全屏遮罩
//   • 顶部居中搜索框，7 列 x 3 行图标网格，底部翻页箭头 + 圆点
//   • 数据源是「桌面 + 公共桌面」的真实内容（文件夹 / 文件 / 快捷方式），
//     不再是 shell:AppsFolder 里那一堆应用、帮助文档和管理工具
// 图标在后台线程逐个提取后增量贴上，面板先出现、图标随后补齐。
class LaunchpadWindow {
public:
    using LaunchCallback = std::function<void(const std::wstring& target)>;

    LaunchpadWindow() = default;
    LaunchpadWindow(const LaunchpadWindow&) = delete;
    LaunchpadWindow& operator=(const LaunchpadWindow&) = delete;
    ~LaunchpadWindow();

    void Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx);
    void Show(HMONITOR monitor, const Theme& theme, float dpiScale, LaunchCallback onLaunch);
    void Hide();
    bool IsVisible() const { return m_visible; }

private:
    static constexpr int kCols = 7;
    static constexpr int kRows = 3;
    static constexpr int kPerPage = kCols * kRows;
    static constexpr float kPreferredW = 900.0f;
    static constexpr float kPreferredH = 540.0f;
    static constexpr float kCorner = 32.0f;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void ComputeLayout();
    void RebuildFilter();
    void RebuildBackdrop();
    void UpdatePanelClip();
    void RedrawPanel();
    void BuildIconSlots();
    void RedrawGridText();
    void RedrawSearch();
    void RedrawDots();
    void UpdateHighlight(int hoverSlot);
    int PageCount() const;
    int HitTestSlot(float dipX, float dipY) const;
    bool InsideSearch(float dipX, float dipY) const;
    bool InsidePrev(float dipX, float dipY) const;
    bool InsideNext(float dipX, float dipY) const;
    void TurnPage(int delta);

    void StartBackgroundLoad();
    void StopBackgroundLoad();

    // ---- 后台加载共享状态 ----
    struct LoadState {
        std::mutex mtx;
        std::vector<LaunchAppEntry> entries;
        std::vector<IconBitmap> icons;
        bool scanned = false;
        bool finished = false;
        bool running = false;
    };

    struct IconSlot {
        wuc::SpriteVisual visual{nullptr};
        wuc::CompositionSurfaceBrush brush{nullptr};
        wuc::CompositionDrawingSurface surface{nullptr};
        int appIndex = -1;   // 当前承载的条目下标（-1 = 空槽）
        bool hasIcon = false;
    };

    HINSTANCE m_hInst = nullptr;
    CompositionHost* m_host = nullptr;
    GraphicsDevice* m_gfx = nullptr;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    wuc::SpriteVisual m_backdrop{nullptr};
    wuc::SpriteVisual m_panel{nullptr};
    wuc::CompositionDrawingSurface m_panelSurface{nullptr};
    wuc::ContainerVisual m_highlightLayer{nullptr};
    wuc::SpriteVisual m_highlight{nullptr};
    wuc::CompositionColorBrush m_highlightBrush{nullptr};
    wuc::ContainerVisual m_iconsLayer{nullptr};
    wuc::SpriteVisual m_gridText{nullptr};
    wuc::CompositionDrawingSurface m_gridTextSurface{nullptr};
    wuc::SpriteVisual m_search{nullptr};
    wuc::CompositionDrawingSurface m_searchSurface{nullptr};
    wuc::SpriteVisual m_dots{nullptr};
    wuc::CompositionDrawingSurface m_dotsSurface{nullptr};

    wuc::CompositionBackdropBrush m_hostBackdrop{nullptr};
    winrt::com_ptr<IDWriteTextFormat> m_nameFormat;
    winrt::com_ptr<IDWriteTextFormat> m_searchFormat;
    winrt::com_ptr<IDWriteTextFormat> m_hintFormat;

    bool m_backdropSupported = false;
    bool m_visible = false;
    Theme m_theme{};
    float m_dpiScale = 1.0f;

    int m_winWidthPx = 1920;
    int m_winHeightPx = 1080;
    float m_dipW = 1920.0f;
    float m_dipH = 1080.0f;

    // 布局（DIP，窗口坐标）
    float m_panelW = kPreferredW;
    float m_panelH = kPreferredH;
    float m_panelX = 0.0f;
    float m_panelY = 0.0f;
    float m_searchX = 0.0f;
    float m_searchY = 22.0f;
    float m_searchW = 560.0f;
    float m_searchH = 36.0f;
    float m_gridX = 0.0f;
    float m_gridY = 0.0f;
    float m_gridW = 0.0f;
    float m_gridH = 0.0f;
    float m_cellW = 120.0f;
    float m_cellH = 130.0f;
    float m_iconSize = 70.0f;
    float m_pageY = 0.0f;

    std::wstring m_query;
    int m_page = 0;
    std::vector<size_t> m_filtered;
    std::vector<IconSlot> m_slots;
    int m_hoverSlot = -1;

    std::shared_ptr<LoadState> m_load;
    std::thread m_loader;
    std::atomic<bool> m_stopLoad{false};

    LaunchCallback m_onLaunch;
};
