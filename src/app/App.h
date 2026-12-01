#pragma once

#include "core/FrameClock.h"
#include "dock/DockWindow.h"

class App {
public:
    int Run(HINSTANCE hInst);

private:
    FrameClock m_clock;
    DockWindow m_dock;
    bool m_animating = true;
};
