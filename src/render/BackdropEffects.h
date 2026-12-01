#pragma once

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.Graphics.h>
#include <windows.graphics.effects.interop.h>
#include <windows.graphics.interop.h>

namespace RenderFx {

namespace wge = winrt::Windows::Graphics::Effects;
namespace wg = winrt::Windows::Graphics;
namespace wf = winrt::Windows::Foundation;
namespace abi_wge = ABI::Windows::Graphics::Effects;
namespace abi_wg = ABI::Windows::Graphics;
namespace abi_wf = ABI::Windows::Foundation;

template <typename Derived>
struct D2DEffectBase : winrt::implements<Derived, wge::IGraphicsEffect, wge::IGraphicsEffectSource,
                                        abi_wge::IGraphicsEffectD2D1Interop> {
    winrt::hstring Name() const { return m_name; }
    void Name(winrt::hstring const& value) { m_name = value; }

    HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(
        LPCWSTR, UINT*, abi_wge::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override {
        return E_INVALIDARG;
    }

    HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = m_source ? 1u : 0u;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSource(UINT index, abi_wge::IGraphicsEffectSource** source) noexcept override {
        if (!source) return E_POINTER;
        *source = nullptr;
        if (index != 0 || !m_source) return E_INVALIDARG;
        return winrt::get_unknown(m_source)->QueryInterface(IID_PPV_ARGS(source));
    }

protected:
    static HRESULT ReturnFloat(float v, abi_wf::IPropertyValue** out) noexcept {
        if (!out) return E_POINTER;
        auto pv = wf::PropertyValue::CreateSingle(v);
        return winrt::get_unknown(pv)->QueryInterface(IID_PPV_ARGS(out));
    }

    static HRESULT ReturnUInt32(uint32_t v, abi_wf::IPropertyValue** out) noexcept {
        if (!out) return E_POINTER;
        auto pv = wf::PropertyValue::CreateUInt32(v);
        return winrt::get_unknown(pv)->QueryInterface(IID_PPV_ARGS(out));
    }

    winrt::hstring m_name;
    wge::IGraphicsEffectSource m_source{nullptr};
};

struct SaturationEffect : D2DEffectBase<SaturationEffect> {
    SaturationEffect(wge::IGraphicsEffectSource source, float saturation) : m_saturation(saturation) {
        m_name = L"Saturation";
        m_source = std::move(source);
    }

    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
        if (!id) return E_POINTER;
        *id = CLSID_D2D1Saturation;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetProperty(UINT index, abi_wf::IPropertyValue** value) noexcept override {
        if (index == D2D1_SATURATION_PROP_SATURATION) return ReturnFloat(m_saturation, value);
        return E_INVALIDARG;
    }

private:
    float m_saturation = 1.45f;
};

struct GaussianBlurEffect : D2DEffectBase<GaussianBlurEffect> {
    GaussianBlurEffect(wge::IGraphicsEffectSource source, float blurSigma) : m_sigma(blurSigma) {
        m_name = L"Blur";
        m_source = std::move(source);
    }

    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
        if (!id) return E_POINTER;
        *id = CLSID_D2D1GaussianBlur;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = 3;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetProperty(UINT index, abi_wf::IPropertyValue** value) noexcept override {
        switch (index) {
            case D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION:
                return ReturnFloat(m_sigma, value);
            case D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION:
                return ReturnUInt32(static_cast<uint32_t>(D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED), value);
            case D2D1_GAUSSIANBLUR_PROP_BORDER_MODE:
                return ReturnUInt32(static_cast<uint32_t>(D2D1_BORDER_MODE_HARD), value);
            default:
                return E_INVALIDARG;
        }
    }

private:
    float m_sigma = 22.0f;
};

// 将 ID2D1Geometry 包装为 WinRT CompositionPathGeometry 所需的 IGeometrySource2D。
struct D2DGeometrySource : winrt::implements<D2DGeometrySource, wg::IGeometrySource2D,
                                             abi_wg::IGeometrySource2DInterop> {
    explicit D2DGeometrySource(winrt::com_ptr<ID2D1Geometry> geometry) : m_geometry(std::move(geometry)) {}

    HRESULT STDMETHODCALLTYPE GetGeometry(ID2D1Geometry** value) noexcept override {
        if (!value) return E_POINTER;
        *value = m_geometry.get();
        if (*value) (*value)->AddRef();
        return *value ? S_OK : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE TryGetGeometryUsingFactory(ID2D1Factory*, ID2D1Geometry** value) noexcept override {
        return GetGeometry(value);
    }

private:
    winrt::com_ptr<ID2D1Geometry> m_geometry;
};

// 基于 HostBackdropBrush 构建「iOS 26 高饱和光学折射 + GPU 高斯模糊」液态玻璃画刷。
inline wuc::CompositionEffectBrush CreateFrostedBackdropBrush(const wuc::Compositor& compositor,
                                                                const wuc::CompositionBackdropBrush& hostBackdrop,
                                                                float blurSigma, float saturation = 1.92f) {
    wuc::CompositionEffectSourceParameter sourceParam(L"backdrop");
    auto sat = winrt::make<SaturationEffect>(sourceParam, saturation);
    auto blur = winrt::make<GaussianBlurEffect>(sat, std::max(4.0f, blurSigma));
    auto factory = compositor.CreateEffectFactory(blur);
    auto effectBrush = factory.CreateBrush();
    effectBrush.SetSourceParameter(L"backdrop", hostBackdrop);
    return effectBrush;
}

}  // namespace RenderFx
