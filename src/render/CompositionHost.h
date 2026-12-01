#pragma once

#include "render/GraphicsDevice.h"

// Windows.UI.Composition 宿主：
//  - 当前线程的 DispatcherQueue（Compositor 必需）
//  - DesktopWindowTarget：把视觉树挂到 HWND（WS_EX_NOREDIRECTIONBITMAP）
//  - CompositionGraphicsDevice：用 D2D 往绘制表面上画内容
class CompositionHost {
public:
    void Initialize(HWND hwnd, GraphicsDevice& gfx);
    void SetRenderingDevice(GraphicsDevice& gfx);

    const wuc::Compositor& GetCompositor() const { return m_compositor; }
    const wuc::ContainerVisual& Root() const { return m_root; }

    wuc::Desktop::DesktopWindowTarget CreateWindowTarget(HWND hwnd, bool isTopMost);
    wuc::CompositionDrawingSurface CreateDrawingSurface(int width, int height);

    // 在绘制表面上用 D2D 绘图。坐标系：左上角 (0,0)，单位为物理像素，已清空为透明。
    template <typename Fn>
    bool Draw(const wuc::CompositionDrawingSurface& surface, int width, int height, Fn&& fn) {
        const auto interop = surface.as<ABI::Windows::UI::Composition::ICompositionDrawingSurfaceInterop>();
        winrt::com_ptr<ID2D1DeviceContext> ctx;
        POINT offset{};
        HRESULT hr = interop->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext), ctx.put_void(), &offset);
        if (FAILED(hr)) {
            NoteFailure(hr);
            return false;
        }
        ctx->SetDpi(96.0f, 96.0f);
        ctx->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x), static_cast<float>(offset.y)));
        ctx->PushAxisAlignedClip(D2D1::RectF(0, 0, static_cast<float>(width), static_cast<float>(height)),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
        ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
        fn(ctx.get());
        ctx->PopAxisAlignedClip();
        hr = interop->EndDraw();
        if (FAILED(hr)) {
            NoteFailure(hr);
            return false;
        }
        return true;
    }

    // 上传预乘 BGRA 像素到绘制表面（1:1）。
    bool Upload(const wuc::CompositionDrawingSurface& surface, int width, int height, const void* bgra);

    bool DeviceLost() const { return m_deviceLost; }
    void ClearDeviceLost() { m_deviceLost = false; }

private:
    void NoteFailure(HRESULT hr);

    winrt::Windows::System::DispatcherQueueController m_dispatcherController{nullptr};
    wuc::Compositor m_compositor{nullptr};
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    wuc::CompositionGraphicsDevice m_graphicsDevice{nullptr};
    bool m_deviceLost = false;
};
