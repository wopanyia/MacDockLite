#include "pch.h"

#include "app/App.h"
#include "app/Config.h"
#include "core/Log.h"
#include "core/StringUtil.h"
#include "shell/IconCache.h"

int App::Run(HINSTANCE hInst) {
    Log::Init(Str::LocalDataDir() + L"\\logs");
    IconCache::Init(Str::LocalDataDir() + L"\\cache");
    LOG(L"MacDock starting...");

    m_clock.Initialize();
    const DockConfig cfg = DockConfig::LoadOrCreateDefault();
    m_dock.Create(hInst, cfg, [this]() { m_animating = true; });
    LOG(L"App: dock created, entering message loop");

    double lastTime = m_clock.Now();
    MSG msg{};

    while (true) {
        if (m_animating) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    LOG(L"App: WM_QUIT in animating loop, code=%d", static_cast<int>(msg.wParam));
                    return static_cast<int>(msg.wParam);
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            const double now = m_clock.Now();
            // 钳制 dt（最多 50ms），避免调试断点或系统休眠恢复后物理积分突变。
            const float dt = static_cast<float>(std::clamp(now - lastTime, 0.0001, 0.050));
            lastTime = now;

            m_animating = m_dock.Step(dt);
            m_clock.WaitForNextFrame();
        } else {
            // 所有弹簧均已静止：阻塞在消息队列上，CPU 占用 0%。
            const BOOL res = GetMessageW(&msg, nullptr, 0, 0);
            if (res <= 0) {
                LOG(L"App: GetMessage returned %d (msg=0x%04X), exiting", res, res == 0 ? msg.message : 0);
                return res == 0 ? static_cast<int>(msg.wParam) : 1;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);

            lastTime = m_clock.Now();
            if (m_animating) {
                // 唤醒瞬间立刻推进首帧，避免额外等待一个刷新周期。
                m_animating = m_dock.Step(1.0f / 120.0f);
            }
        }
    }
}
