#include "pch.h"

#include "core/FrameClock.h"
#include "core/Log.h"

void FrameClock::Initialize() {
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    m_invFrequency = 1.0 / static_cast<double>(freq.QuadPart);

    if (HMODULE dcomp = LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        m_waitForClock = reinterpret_cast<WaitForClockFn>(
            reinterpret_cast<void*>(GetProcAddress(dcomp, "DCompositionWaitForCompositorClock")));
    }
    LOG(L"FrameClock: %s", m_waitForClock ? L"DCompositionWaitForCompositorClock" : L"DwmFlush");
}

double FrameClock::Now() const {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * m_invFrequency;
}

void FrameClock::WaitForNextFrame() {
    if (m_waitForClock) {
        // 超时保护：DWM 空闲时合成时钟可能暂停
        const DWORD result = m_waitForClock(0, nullptr, 50);
        if (result != WAIT_FAILED) return;
    }
    if (FAILED(DwmFlush())) Sleep(4);
}
