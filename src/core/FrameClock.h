#pragma once

// 帧时钟：
//  - Windows 11：DCompositionWaitForCompositorClock，与 DWM 合成时钟严格对齐（自动适配 60~240Hz / VRR）
//  - Windows 10：回退到 DwmFlush
//  - QueryPerformanceCounter 提供高精度 Delta Time
class FrameClock {
public:
    void Initialize();
    double Now() const;
    void WaitForNextFrame();
    bool HasCompositorClock() const { return m_waitForClock != nullptr; }

private:
    using WaitForClockFn = DWORD(WINAPI*)(UINT, const HANDLE*, DWORD);
    WaitForClockFn m_waitForClock = nullptr;
    double m_invFrequency = 0.0;
};
