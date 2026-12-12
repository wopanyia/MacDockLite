#pragma once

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

// 仿 macOS 启动台：全屏毛玻璃遮罩 + 搜索框 + 多页应用网格。
// 应用列表在后台线程扫描（shell:AppsFolder），图标逐个提取后增量贴上来，
// 保证面板 1 帧内先出现、图标随后补齐，不会因为枚举 200 个应用而卡住 UI 线程。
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
    static constexpr int kRows = 4;
    static constexpr int kPerPage = kCols * kRows;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void ComputeLayout();
    void RebuildFilter();
    void RebuildBackdrop();
    void BuildIconSlots();
    void RedrawGridText();
    void RedrawSearch();
    void RedrawDots();
    void UpdateHighlight(int hoverSlot);
    int HitTestSlot(float dipX, float dipY) const;
    int HoverSlotAt(float dipX, float dipY) const;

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
        int appIndex = -1;   // 当前承载的应用下标（-1 = 空槽）
        bool hasIcon = false;
    };

    HINSTANCE m_hInst = nullptr;
    CompositionHost* m_host = nullptr;
    GraphicsDevice* m_gfx = nullptr;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    wuc::SpriteVisual m_backdrop{nullptr};
    wuc::SpriteVisual m_tint{nullptr};
    wuc::CompositionColorBrush m_tintBrush{nullptr};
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

    // 布局（DIP）
    float m_cellW = 140.0f;
    float m_cellH = 120.0f;
    float m_iconSize = 72.0f;
    float m_gridTop = 0.0f;
    float m_gridLeft = 0.0f;
    float m_searchW = 400.0f;
    float m_searchH = 40.0f;
    float m_searchTop = 0.0f;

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
