#pragma once

// Dock 的 Z 序管理 —— 移植自 Lume 的 DockDesktopLayer。
//
// 核心思想：**Dock 默认不置顶**。
//   普通常驻状态下，Dock 被插到「最上层普通应用窗口」的下方（ApplicationCeiling），
//   因此任何最大化的窗口都会自然盖住 Dock，不需要隐藏/显示，也不会抢占焦点。
//   只有在「召唤」状态（鼠标触边、指针停在 Dock 上、菜单/启动台打开）才临时 HWND_TOPMOST，
//   松手后立即降回普通层。
//
// 这样解决的正是「置顶不下去了」：以前 Dock 常驻 WS_EX_TOPMOST，
// 任何窗口都压不下去；现在它和普通窗口一样遵守 Z 序。
//
// Z 序维护由 WinEvent 事件驱动（前台切换 / 最小化 / 窗口销毁 / 重排 / 遮挡），
// 不做每帧枚举；仅当事件钩子安装失败时才退化为 1.5 秒轮询。
class DockZOrder {
public:
    static constexpr UINT Message = WM_APP + 0x7d1;
    static constexpr UINT_PTR FallbackTimer = 0x7d1;

    DockZOrder() = default;
    DockZOrder(const DockZOrder&) = delete;
    DockZOrder& operator=(const DockZOrder&) = delete;
    ~DockZOrder() { Stop(); }

    void Start(HWND render, HWND input);
    void Stop();

    // 召唤：true = 临时置顶（触边/悬停/菜单），false = 回到普通层。
    void SetSummoned(bool on);
    bool Summoned() const { return m_summoned; }

    // 请求一次重新摆放（异步投递到渲染窗口，避免在 WinEvent 回调里改 Z 序）。
    void Request();
    // 实际执行摆放（在渲染窗口的消息处理里调用）。
    void Place();

private:
    static void CALLBACK EventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child,
                                   DWORD thread, DWORD time);

    HWND m_render = nullptr;
    HWND m_input = nullptr;
    HWINEVENTHOOK m_hooks[4]{};
    bool m_pending = false;
    bool m_summoned = false;
    bool m_fallback = false;
};
