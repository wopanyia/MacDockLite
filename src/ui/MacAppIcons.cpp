#include "pch.h"

#include "core/MathUtil.h"
#include "core/StringUtil.h"
#include "shell/AppResolver.h"
#include "ui/MacAppIcons.h"

namespace {

bool ContainsAny(const std::wstring& hay, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (hay.find(n) != std::wstring::npos) return true;
    }
    return false;
}

winrt::com_ptr<ID2D1LinearGradientBrush> MakeLinearGrad(ID2D1RenderTarget* rt, float x0, float y0, float x1,
                                                        float y1, D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    winrt::com_ptr<ID2D1GradientStopCollection> col;
    rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, col.put());
    winrt::com_ptr<ID2D1LinearGradientBrush> b;
    if (col) {
        rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1)), col.get(),
            b.put());
    }
    return b;
}

winrt::com_ptr<ID2D1SolidColorBrush> MakeSolid(ID2D1RenderTarget* rt, float r, float g, float b,
                                               float a = 1.0f) {
    winrt::com_ptr<ID2D1SolidColorBrush> br;
    rt->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), br.put());
    return br;
}

winrt::com_ptr<ID2D1StrokeStyle> MakeRoundStroke(ID2D1Factory* factory) {
    winrt::com_ptr<ID2D1StrokeStyle> st;
    D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory->CreateStrokeStyle(p, nullptr, 0, st.put());
    return st;
}

void DrawSquircleShadowAndBase(ID2D1RenderTarget* rt, float s, ID2D1Brush* fillBrush,
                               bool lightRim = true) {
    const float pad = s * 0.085f;
    const float rad = s * 0.225f;
    // 多层柔和接触阴影
    for (int i = 3; i >= 1; --i) {
        const float expand = static_cast<float>(i) * s * 0.011f;
        const float yOff = static_cast<float>(i) * s * 0.012f;
        auto sh = MakeSolid(rt, 0.0f, 0.0f, 0.0f, 0.065f * (4 - i));
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(pad - expand, pad - expand * 0.4f + yOff, s - pad + expand,
                                          s - pad + expand + yOff),
                              rad + expand, rad + expand),
            sh.get());
    }
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(pad, pad, s - pad, s - pad), rad, rad);
    rt->FillRoundedRectangle(rr, fillBrush);

    // 顶部微高光边缘（Apple 图标立体玻璃质感）
    auto rim = MakeLinearGrad(rt, 0, pad, 0, s - pad,
                              D2D1::ColorF(1, 1, 1, lightRim ? 0.42f : 0.22f),
                              D2D1::ColorF(0, 0, 0, 0.18f));
    const float inset = std::max(1.0f, s * 0.008f);
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(pad + inset, pad + inset, s - pad - inset, s - pad - inset),
                          rad - inset, rad - inset),
        rim.get(), std::max(1.2f, s * 0.012f));
}

}  // namespace

MacSystemIconKind MacAppIcons::Identify(const std::wstring& target, const std::wstring& name,
                                        bool isFolderStack, bool isTrash, bool trashHasItems) {
    if (isTrash) return trashHasItems ? MacSystemIconKind::TrashFull : MacSystemIconKind::TrashEmpty;

    const std::wstring t = AppResolver::NormalizeLower(Str::ExpandEnv(target));
    const std::wstring n = AppResolver::NormalizeLower(name);
    const ResolvedAppIdentity resolved = AppResolver::ResolveConfigTarget(target, name);
    const std::wstring& exe = resolved.exeNameLower;

    if (t.find(L"recyclebinfolder") != std::wstring::npos) {
        return trashHasItems ? MacSystemIconKind::TrashFull : MacSystemIconKind::TrashEmpty;
    }

    if (isFolderStack) {
        if (ContainsAny(t, {L"\\downloads", L"download"}) || n == L"下载" || n == L"downloads") {
            return MacSystemIconKind::DownloadsFolder;
        }
        return MacSystemIconKind::GenericFolder;
    }

    // 1. 访达 / 文件资源管理器
    if (exe == L"explorer.exe" ||
        ContainsAny(t, {L"\\explorer.exe", L"mycomputerfolder", L"microsoft.windows.explorer"}) ||
        n == L"文件资源管理器" || n == L"资源管理器" || n == L"此电脑" || n == L"访达 (资源管理器)") {
        return MacSystemIconKind::Finder;
    }

    // 2. 终端 / PowerShell / CMD
    if (exe == L"wt.exe" || exe == L"cmd.exe" || exe == L"powershell.exe" || exe == L"pwsh.exe" ||
        exe == L"windowsterminal.exe" ||
        ContainsAny(t, {L"\\wt.exe", L"windowsterminal", L"\\powershell.exe", L"\\pwsh.exe", L"\\cmd.exe"}) ||
        n == L"windows 终端" || n == L"终端" || n == L"命令提示符") {
        return MacSystemIconKind::Terminal;
    }

    // 3. 备忘录 / 记事本
    if (exe == L"notepad.exe" || ContainsAny(t, {L"\\notepad.exe", L"windowsnotepad"}) || n == L"记事本") {
        return MacSystemIconKind::Notes;
    }

    // 4. 画图
    if (exe == L"mspaint.exe" || ContainsAny(t, {L"\\mspaint.exe", L"microsoft.paint"}) || n == L"画图" ||
        n == L"paint") {
        return MacSystemIconKind::ArtStudio;
    }

    // 5. 计算器
    if (exe == L"calc.exe" || exe == L"calculatorapp.exe" ||
        ContainsAny(t, {L"windowscalculator", L"\\calc.exe", L"calculatorapp.exe"}) || n == L"计算器") {
        return MacSystemIconKind::Calculator;
    }

    // 6. 系统设置 / 控制面板
    if (t.rfind(L"ms-settings:", 0) == 0 || exe == L"systemsettings.exe" || exe == L"control.exe" ||
        ContainsAny(t, {L"immersivecontrolpanel", L"systemsettings.exe", L"\\control.exe"}) ||
        n == L"设置" || n == L"系统设置" || n == L"控制面板") {
        return MacSystemIconKind::SystemSettings;
    }

    // 7. 活动监视器 / 任务管理器
    if (exe == L"taskmgr.exe" || exe == L"resmon.exe" || exe == L"perfmon.exe" ||
        ContainsAny(t, {L"\\taskmgr.exe", L"\\resmon.exe", L"\\perfmon.exe"}) || n == L"任务管理器") {
        return MacSystemIconKind::ActivityMonitor;
    }

    // 8. 照片
    if (ContainsAny(t, {L"microsoft.windows.photos", L"microsoft.photos"})) {
        return MacSystemIconKind::Photos;
    }

    // 9. 应用商店
    if (ContainsAny(t, {L"microsoft.windowsstore", L"winstore.app"})) {
        return MacSystemIconKind::AppStore;
    }

    // 10. 邮件
    if (ContainsAny(t, {L"windowscommunicationsapps", L"outlookforwindows"})) {
        return MacSystemIconKind::Mail;
    }

    // 11. 相机
    if (ContainsAny(t, {L"microsoft.windowscamera"})) {
        return MacSystemIconKind::Camera;
    }

    // 12. 截图工具
    if (ContainsAny(t, {L"screenclippinghost", L"snippingtool", L"screensketch"})) {
        return MacSystemIconKind::Screenshot;
    }

    // 13. 时钟
    if (ContainsAny(t, {L"windowsalarms"})) {
        return MacSystemIconKind::Clock;
    }

    // 14. 若目标是真实目录（如用户固定的文件夹）
    if (t.size() >= 3 && t[1] == L':') {
        const DWORD attr = GetFileAttributesW(t.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (ContainsAny(t, {L"\\downloads"})) return MacSystemIconKind::DownloadsFolder;
            return MacSystemIconKind::GenericFolder;
        }
    }

    return MacSystemIconKind::None;
}

IconBitmap MacAppIcons::TryRenderForTarget(const std::wstring& target, const std::wstring& name, int sizePx,
                                           bool isFolderStack, bool isTrash, bool trashHasItems) {
    const MacSystemIconKind kind = Identify(target, name, isFolderStack, isTrash, trashHasItems);
    if (kind == MacSystemIconKind::None) return {};
    return Render(kind, sizePx);
}

IconBitmap MacAppIcons::Render(MacSystemIconKind kind, int sizePx) {
    if (kind == MacSystemIconKind::None) return {};
    const int sz = std::clamp(sizePx, 64, 256);
    const float s = static_cast<float>(sz);

    winrt::com_ptr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wic.put()))) ||
        !wic) {
        return {};
    }

    winrt::com_ptr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmap(static_cast<UINT>(sz), static_cast<UINT>(sz), GUID_WICPixelFormat32bppPBGRA,
                                 WICBitmapCacheOnDemand, wicBmp.put())) ||
        !wicBmp) {
        return {};
    }

    winrt::com_ptr<ID2D1Factory1> d2dFactory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(d2dFactory.put()))) ||
        !d2dFactory) {
        return {};
    }

    const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    winrt::com_ptr<ID2D1RenderTarget> rt;
    if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicBmp.get(), rtProps, rt.put())) || !rt) {
        return {};
    }

    auto roundStroke = MakeRoundStroke(d2dFactory.get());
    const float pad = s * 0.085f;
    const float rad = s * 0.225f;
    const D2D1_ROUNDED_RECT baseRR = D2D1::RoundedRect(D2D1::RectF(pad, pad, s - pad, s - pad), rad, rad);

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    switch (kind) {
        case MacSystemIconKind::Finder: {
            // 1:1 macOS Finder 访达双色蓝笑脸图标
            auto rightLight = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                             D2D1::ColorF(0.84f, 0.93f, 1.0f, 1.0f),
                                             D2D1::ColorF(0.67f, 0.83f, 0.98f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, rightLight.get(), true);

            // 裁剪到超椭圆内部绘制左半边深海蓝曲面
            winrt::com_ptr<ID2D1RoundedRectangleGeometry> clipGeo;
            d2dFactory->CreateRoundedRectangleGeometry(baseRR, clipGeo.put());
            winrt::com_ptr<ID2D1Layer> layer;
            rt->CreateLayer(nullptr, layer.put());
            if (clipGeo && layer) {
                rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.get()), layer.get());

                winrt::com_ptr<ID2D1PathGeometry> leftFace;
                d2dFactory->CreatePathGeometry(leftFace.put());
                winrt::com_ptr<ID2D1GeometrySink> sink;
                if (leftFace && SUCCEEDED(leftFace->Open(sink.put()))) {
                    sink->BeginFigure(D2D1::Point2F(pad - 2.0f, pad - 2.0f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(s * 0.54f, pad - 2.0f));
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(s * 0.47f, s * 0.36f),
                                                        D2D1::Point2F(s * 0.46f, s * 0.48f),
                                                        D2D1::Point2F(s * 0.46f, s * 0.54f)));
                    sink->AddLine(D2D1::Point2F(s * 0.54f, s * 0.54f));
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(s * 0.52f, s * 0.72f),
                                                        D2D1::Point2F(s * 0.51f, s * 0.84f),
                                                        D2D1::Point2F(s * 0.53f, s - pad + 2.0f)));
                    sink->AddLine(D2D1::Point2F(pad - 2.0f, s - pad + 2.0f));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    auto leftBlue = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                                   D2D1::ColorF(0.14f, 0.62f, 0.99f, 1.0f),
                                                   D2D1::ColorF(0.08f, 0.42f, 0.92f, 1.0f));
                    rt->FillGeometry(leftFace.get(), leftBlue.get());
                }

                // 中线鼻子轮廓与微笑弧线
                auto darkInk = MakeSolid(rt.get(), 0.10f, 0.16f, 0.28f, 0.92f);
                winrt::com_ptr<ID2D1PathGeometry> nosePath, smilePath;
                d2dFactory->CreatePathGeometry(nosePath.put());
                if (nosePath && SUCCEEDED(nosePath->Open(sink.put()))) {
                    sink->BeginFigure(D2D1::Point2F(s * 0.535f, pad + s * 0.04f), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(s * 0.47f, s * 0.35f),
                                                        D2D1::Point2F(s * 0.46f, s * 0.47f),
                                                        D2D1::Point2F(s * 0.46f, s * 0.54f)));
                    sink->AddLine(D2D1::Point2F(s * 0.545f, s * 0.54f));
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(s * 0.52f, s * 0.70f),
                                                        D2D1::Point2F(s * 0.515f, s * 0.82f),
                                                        D2D1::Point2F(s * 0.53f, s - pad - s * 0.03f)));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    rt->DrawGeometry(nosePath.get(), darkInk.get(), s * 0.022f, roundStroke.get());
                }

                // 双眼
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(s * 0.31f, s * 0.32f, s * 0.355f, s * 0.43f), s * 0.022f,
                                      s * 0.022f),
                    darkInk.get());
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(s * 0.655f, s * 0.32f, s * 0.70f, s * 0.43f), s * 0.022f,
                                      s * 0.022f),
                    darkInk.get());

                // 标志性上扬微笑
                d2dFactory->CreatePathGeometry(smilePath.put());
                if (smilePath && SUCCEEDED(smilePath->Open(sink.put()))) {
                    sink->BeginFigure(D2D1::Point2F(s * 0.28f, s * 0.64f), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(s * 0.40f, s * 0.78f),
                                                        D2D1::Point2F(s * 0.61f, s * 0.78f),
                                                        D2D1::Point2F(s * 0.73f, s * 0.64f)));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    rt->DrawGeometry(smilePath.get(), darkInk.get(), s * 0.030f, roundStroke.get());
                }

                rt->PopLayer();
            }
            break;
        }

        case MacSystemIconKind::Terminal: {
            // macOS Terminal 深空曜石框 + 银色铝制外圈 + 纯白 >_
            auto silverRim = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                            D2D1::ColorF(0.76f, 0.79f, 0.84f, 1.0f),
                                            D2D1::ColorF(0.42f, 0.45f, 0.50f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, silverRim.get(), true);
            const float inPad = pad + s * 0.042f;
            const float inRad = rad - s * 0.032f;
            auto darkScreen = MakeLinearGrad(rt.get(), 0, inPad, 0, s - inPad,
                                             D2D1::ColorF(0.14f, 0.15f, 0.18f, 1.0f),
                                             D2D1::ColorF(0.06f, 0.07f, 0.09f, 1.0f));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(inPad, inPad, s - inPad, s - inPad), inRad, inRad),
                darkScreen.get());

            auto whiteB = MakeSolid(rt.get(), 0.96f, 0.98f, 1.0f, 0.98f);
            const float sw = s * 0.055f;
            rt->DrawLine(D2D1::Point2F(s * 0.25f, s * 0.31f), D2D1::Point2F(s * 0.41f, s * 0.43f),
                         whiteB.get(), sw, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.41f, s * 0.43f), D2D1::Point2F(s * 0.25f, s * 0.55f),
                         whiteB.get(), sw, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.46f, s * 0.56f), D2D1::Point2F(s * 0.65f, s * 0.56f),
                         whiteB.get(), sw, roundStroke.get());
            break;
        }

        case MacSystemIconKind::Notes: {
            // macOS Notes 备忘录：白色信纸底 + 金黄色顶栏 + 横线纹理
            auto paperBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                          D2D1::ColorF(1.0f, 1.0f, 0.99f, 1.0f),
                                          D2D1::ColorF(0.93f, 0.93f, 0.95f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, paperBg.get(), true);

            winrt::com_ptr<ID2D1RoundedRectangleGeometry> clipGeo;
            d2dFactory->CreateRoundedRectangleGeometry(baseRR, clipGeo.put());
            winrt::com_ptr<ID2D1Layer> layer;
            rt->CreateLayer(nullptr, layer.put());
            if (clipGeo && layer) {
                rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.get()), layer.get());
                auto yellowTop = MakeLinearGrad(rt.get(), 0, pad, 0, s * 0.33f,
                                                D2D1::ColorF(1.0f, 0.85f, 0.18f, 1.0f),
                                                D2D1::ColorF(0.96f, 0.72f, 0.08f, 1.0f));
                rt->FillRectangle(D2D1::RectF(pad, pad, s - pad, s * 0.33f), yellowTop.get());

                auto seamB = MakeSolid(rt.get(), 0.78f, 0.58f, 0.10f, 0.55f);
                rt->DrawLine(D2D1::Point2F(pad, s * 0.33f), D2D1::Point2F(s - pad, s * 0.33f), seamB.get(),
                             std::max(1.2f, s * 0.012f));

                auto ruleB = MakeSolid(rt.get(), 0.76f, 0.79f, 0.84f, 0.75f);
                for (int i = 0; i < 4; ++i) {
                    const float ly = s * (0.47f + i * 0.115f);
                    rt->DrawLine(D2D1::Point2F(s * 0.18f, ly), D2D1::Point2F(s * 0.82f, ly), ruleB.get(),
                                 std::max(1.2f, s * 0.012f));
                }
                rt->PopLayer();
            }
            break;
        }

        case MacSystemIconKind::ArtStudio: {
            // macOS Freeform / Art 画板图标：珠光白超椭圆 + 绚丽色彩圆环 + 斜向精致画笔
            auto studioBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                           D2D1::ColorF(0.99f, 0.99f, 1.0f, 1.0f),
                                           D2D1::ColorF(0.90f, 0.93f, 0.98f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, studioBg.get(), true);

            static const D2D1_COLOR_F kDots[5] = {
                D2D1::ColorF(1.0f, 0.27f, 0.23f, 0.95f),
                D2D1::ColorF(1.0f, 0.62f, 0.04f, 0.95f),
                D2D1::ColorF(0.20f, 0.78f, 0.35f, 0.95f),
                D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.95f),
                D2D1::ColorF(0.69f, 0.32f, 0.87f, 0.95f),
            };
            for (int i = 0; i < 5; ++i) {
                const float a = -2.35f + i * 0.62f;
                const float dx = s * 0.46f + std::cos(a) * s * 0.21f;
                const float dy = s * 0.52f + std::sin(a) * s * 0.21f;
                winrt::com_ptr<ID2D1SolidColorBrush> db;
                rt->CreateSolidColorBrush(kDots[i], db.put());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), s * 0.068f, s * 0.068f), db.get());
            }

            // 斜向 Apple Pencil / 画笔
            auto penBody = MakeLinearGrad(rt.get(), s * 0.38f, s * 0.68f, s * 0.76f, s * 0.26f,
                                          D2D1::ColorF(0.18f, 0.22f, 0.30f, 1.0f),
                                          D2D1::ColorF(0.32f, 0.38f, 0.48f, 1.0f));
            rt->DrawLine(D2D1::Point2F(s * 0.43f, s * 0.63f), D2D1::Point2F(s * 0.74f, s * 0.30f),
                         penBody.get(), s * 0.085f, roundStroke.get());
            auto tipB = MakeSolid(rt.get(), 1.0f, 0.58f, 0.0f, 1.0f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.39f, s * 0.67f), s * 0.045f, s * 0.045f),
                            tipB.get());
            break;
        }

        case MacSystemIconKind::Calculator: {
            // 1:1 macOS Calculator 计算器（深空灰机身 + 显示屏 + 经典橙色运算键）
            auto bodyBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                         D2D1::ColorF(0.24f, 0.25f, 0.28f, 1.0f),
                                         D2D1::ColorF(0.14f, 0.15f, 0.17f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, bodyBg.get(), false);

            auto lcdB = MakeSolid(rt.get(), 0.08f, 0.09f, 0.11f, 0.95f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.19f, s * 0.18f, s * 0.81f, s * 0.34f), s * 0.045f,
                                  s * 0.045f),
                lcdB.get());

            auto numB = MakeSolid(rt.get(), 0.48f, 0.50f, 0.54f, 0.96f);
            auto topB = MakeSolid(rt.get(), 0.68f, 0.70f, 0.74f, 0.96f);
            auto orangeB = MakeSolid(rt.get(), 1.0f, 0.62f, 0.04f, 1.0f);
            const float btnR = s * 0.058f;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const float cx = s * (0.255f + c * 0.163f);
                    const float cy = s * (0.455f + r * 0.155f);
                    ID2D1Brush* b = (c == 3) ? orangeB.get() : (r == 0 ? topB.get() : numB.get());
                    if (r == 2 && c == 0) {
                        // 宽 0 键
                        rt->FillRoundedRectangle(
                            D2D1::RoundedRect(
                                D2D1::RectF(cx - btnR, cy - btnR, cx + s * 0.163f + btnR, cy + btnR), btnR,
                                btnR),
                            numB.get());
                        ++c;
                    } else {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), btnR, btnR), b);
                    }
                }
            }
            break;
        }

        case MacSystemIconKind::SystemSettings: {
            // 1:1 macOS System Settings 银灰金属拉丝底 + 精密多层齿轮
            auto metalBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                          D2D1::ColorF(0.84f, 0.86f, 0.90f, 1.0f),
                                          D2D1::ColorF(0.56f, 0.59f, 0.64f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, metalBg.get(), true);

            const float cx = s * 0.5f;
            const float cy = s * 0.5f;
            auto darkWell = MakeSolid(rt.get(), 0.20f, 0.22f, 0.26f, 0.95f);
            auto gearMetal = MakeLinearGrad(rt.get(), 0, s * 0.20f, 0, s * 0.80f,
                                            D2D1::ColorF(0.96f, 0.97f, 0.99f, 1.0f),
                                            D2D1::ColorF(0.68f, 0.71f, 0.76f, 1.0f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.305f, s * 0.305f), darkWell.get());

            // 外围 12 齿
            for (int i = 0; i < 12; ++i) {
                const float a = static_cast<float>(i) * (mathx::kPi / 6.0f);
                rt->DrawLine(
                    D2D1::Point2F(cx + std::cos(a) * s * 0.20f, cy + std::sin(a) * s * 0.20f),
                    D2D1::Point2F(cx + std::cos(a) * s * 0.285f, cy + std::sin(a) * s * 0.285f),
                    gearMetal.get(), s * 0.052f, roundStroke.get());
            }
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.21f, s * 0.21f), gearMetal.get(),
                            s * 0.056f);
            // 内部三辐条 + 轴心
            for (int i = 0; i < 3; ++i) {
                const float a = -mathx::kPi * 0.5f + static_cast<float>(i) * (2.0f * mathx::kPi / 3.0f);
                rt->DrawLine(D2D1::Point2F(cx, cy),
                             D2D1::Point2F(cx + std::cos(a) * s * 0.19f, cy + std::sin(a) * s * 0.19f),
                             gearMetal.get(), s * 0.036f, roundStroke.get());
            }
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.068f, s * 0.068f), gearMetal.get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.030f, s * 0.030f), darkWell.get());
            break;
        }

        case MacSystemIconKind::ActivityMonitor: {
            // macOS Activity Monitor 活动监视器（深色屏幕 + 翠绿心电波形）
            auto frameBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                          D2D1::ColorF(0.24f, 0.26f, 0.30f, 1.0f),
                                          D2D1::ColorF(0.12f, 0.14f, 0.17f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, frameBg.get(), false);

            const float inP = pad + s * 0.045f;
            auto scrBg = MakeSolid(rt.get(), 0.06f, 0.09f, 0.09f, 0.98f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(inP, inP, s - inP, s - inP), rad - s * 0.03f, rad - s * 0.03f),
                scrBg.get());

            auto gridB = MakeSolid(rt.get(), 0.18f, 0.82f, 0.46f, 0.14f);
            for (int i = 1; i <= 3; ++i) {
                const float pos = inP + (s - inP * 2.0f) * (i * 0.25f);
                rt->DrawLine(D2D1::Point2F(inP, pos), D2D1::Point2F(s - inP, pos), gridB.get(), 1.0f);
                rt->DrawLine(D2D1::Point2F(pos, inP), D2D1::Point2F(pos, s - inP), gridB.get(), 1.0f);
            }

            winrt::com_ptr<ID2D1PathGeometry> ecg;
            d2dFactory->CreatePathGeometry(ecg.put());
            winrt::com_ptr<ID2D1GeometrySink> sink;
            if (ecg && SUCCEEDED(ecg->Open(sink.put()))) {
                sink->BeginFigure(D2D1::Point2F(s * 0.17f, s * 0.54f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine(D2D1::Point2F(s * 0.34f, s * 0.54f));
                sink->AddLine(D2D1::Point2F(s * 0.41f, s * 0.38f));
                sink->AddLine(D2D1::Point2F(s * 0.48f, s * 0.72f));
                sink->AddLine(D2D1::Point2F(s * 0.56f, s * 0.26f));
                sink->AddLine(D2D1::Point2F(s * 0.64f, s * 0.58f));
                sink->AddLine(D2D1::Point2F(s * 0.70f, s * 0.50f));
                sink->AddLine(D2D1::Point2F(s * 0.83f, s * 0.50f));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();

                auto glowB = MakeSolid(rt.get(), 0.20f, 0.92f, 0.48f, 0.30f);
                auto pulseB = MakeSolid(rt.get(), 0.24f, 0.96f, 0.52f, 1.0f);
                rt->DrawGeometry(ecg.get(), glowB.get(), s * 0.065f, roundStroke.get());
                rt->DrawGeometry(ecg.get(), pulseB.get(), s * 0.028f, roundStroke.get());
            }
            break;
        }

        case MacSystemIconKind::DownloadsFolder:
        case MacSystemIconKind::GenericFolder: {
            // macOS Aqua 天空蓝圆润文件夹（下载堆栈带白色下箭头）
            auto shadowB = MakeSolid(rt.get(), 0, 0, 0, 0.18f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.10f, s * 0.22f, s * 0.90f, s * 0.88f), s * 0.11f,
                                  s * 0.11f),
                shadowB.get());

            // 后层文件夹标签页
            auto backTab = MakeLinearGrad(rt.get(), 0, s * 0.16f, 0, s * 0.45f,
                                          D2D1::ColorF(0.26f, 0.70f, 0.98f, 1.0f),
                                          D2D1::ColorF(0.14f, 0.54f, 0.90f, 1.0f));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.10f, s * 0.16f, s * 0.46f, s * 0.38f), s * 0.075f,
                                  s * 0.075f),
                backTab.get());
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.10f, s * 0.23f, s * 0.90f, s * 0.84f), s * 0.10f,
                                  s * 0.10f),
                backTab.get());

            // 前层明亮天空蓝袋面
            auto frontPocket = MakeLinearGrad(rt.get(), 0, s * 0.30f, 0, s * 0.85f,
                                              D2D1::ColorF(0.47f, 0.83f, 1.0f, 1.0f),
                                              D2D1::ColorF(0.18f, 0.63f, 0.97f, 1.0f));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.095f, s * 0.31f, s * 0.905f, s * 0.85f), s * 0.105f,
                                  s * 0.105f),
                frontPocket.get());
            auto topEdge = MakeSolid(rt.get(), 1, 1, 1, 0.48f);
            rt->DrawLine(D2D1::Point2F(s * 0.16f, s * 0.32f), D2D1::Point2F(s * 0.84f, s * 0.32f),
                         topEdge.get(), std::max(1.2f, s * 0.014f), roundStroke.get());

            if (kind == MacSystemIconKind::DownloadsFolder) {
                auto badgeB = MakeSolid(rt.get(), 0.06f, 0.42f, 0.82f, 0.86f);
                const float cx = s * 0.5f;
                const float cy = s * 0.585f;
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.145f, s * 0.145f), badgeB.get());
                auto wB = MakeSolid(rt.get(), 1, 1, 1, 0.96f);
                rt->DrawLine(D2D1::Point2F(cx, cy - s * 0.075f), D2D1::Point2F(cx, cy + s * 0.055f), wB.get(),
                             s * 0.032f, roundStroke.get());
                rt->DrawLine(D2D1::Point2F(cx - s * 0.055f, cy + s * 0.005f),
                             D2D1::Point2F(cx, cy + s * 0.062f), wB.get(), s * 0.032f, roundStroke.get());
                rt->DrawLine(D2D1::Point2F(cx + s * 0.055f, cy + s * 0.005f),
                             D2D1::Point2F(cx, cy + s * 0.062f), wB.get(), s * 0.032f, roundStroke.get());
            }
            break;
        }

        case MacSystemIconKind::TrashEmpty:
        case MacSystemIconKind::TrashFull: {
            // 1:1 macOS 银白磨砂金属废纸篓（满状态内置立体揉皱纸团）
            auto shadowB = MakeSolid(rt.get(), 0, 0, 0, 0.22f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.88f), s * 0.28f, s * 0.055f),
                            shadowB.get());

            // 若废纸篓有内容，先在桶口绘制立体纸团
            if (kind == MacSystemIconKind::TrashFull) {
                auto p1 = MakeSolid(rt.get(), 0.96f, 0.97f, 0.99f, 1.0f);
                auto p2 = MakeSolid(rt.get(), 0.78f, 0.88f, 1.0f, 1.0f);
                auto p3 = MakeSolid(rt.get(), 1.0f, 0.93f, 0.74f, 1.0f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.39f, s * 0.26f), s * 0.11f, s * 0.09f),
                                p2.get());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.60f, s * 0.25f), s * 0.12f, s * 0.095f),
                                p3.get());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.50f, s * 0.22f), s * 0.13f, s * 0.10f),
                                p1.get());
            }

            // 桶身梯形路径
            winrt::com_ptr<ID2D1PathGeometry> bodyGeo;
            d2dFactory->CreatePathGeometry(bodyGeo.put());
            winrt::com_ptr<ID2D1GeometrySink> sink;
            if (bodyGeo && SUCCEEDED(bodyGeo->Open(sink.put()))) {
                sink->BeginFigure(D2D1::Point2F(s * 0.22f, s * 0.24f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(s * 0.78f, s * 0.24f));
                sink->AddLine(D2D1::Point2F(s * 0.71f, s * 0.84f));
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(s * 0.69f, s * 0.90f),
                                                    D2D1::Point2F(s * 0.31f, s * 0.90f),
                                                    D2D1::Point2F(s * 0.29f, s * 0.84f)));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();

                auto binGrad = MakeLinearGrad(rt.get(), s * 0.22f, 0, s * 0.78f, 0,
                                              D2D1::ColorF(0.80f, 0.83f, 0.88f, 0.95f),
                                              D2D1::ColorF(0.95f, 0.97f, 1.0f, 0.96f));
                rt->FillGeometry(bodyGeo.get(), binGrad.get());
                auto rimStroke = MakeSolid(rt.get(), 0.56f, 0.60f, 0.66f, 0.85f);
                rt->DrawGeometry(bodyGeo.get(), rimStroke.get(), std::max(1.2f, s * 0.014f));
            }

            // 纵向金属网纹凹槽
            auto grooveB = MakeSolid(rt.get(), 0.50f, 0.54f, 0.62f, 0.42f);
            for (int i = -2; i <= 2; ++i) {
                const float xTop = s * (0.5f + i * 0.095f);
                const float xBot = s * (0.5f + i * 0.076f);
                rt->DrawLine(D2D1::Point2F(xTop, s * 0.32f), D2D1::Point2F(xBot, s * 0.81f), grooveB.get(),
                             s * 0.018f, roundStroke.get());
            }

            // 桶口椭圆金属环
            auto mouthIn = MakeSolid(rt.get(), 0.30f, 0.33f, 0.39f, kind == MacSystemIconKind::TrashFull ? 0.45f : 0.88f);
            auto mouthRim = MakeSolid(rt.get(), 0.96f, 0.98f, 1.0f, 0.98f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.24f), s * 0.28f, s * 0.055f),
                            mouthIn.get());
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.24f), s * 0.28f, s * 0.055f),
                            mouthRim.get(), s * 0.022f);
            break;
        }

        case MacSystemIconKind::Photos: {
            auto whiteBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                          D2D1::ColorF(1, 1, 1, 1), D2D1::ColorF(0.93f, 0.94f, 0.97f, 1));
            DrawSquircleShadowAndBase(rt.get(), s, whiteBg.get(), true);
            static const D2D1_COLOR_F kPetals[8] = {
                D2D1::ColorF(1.0f, 0.23f, 0.19f, 0.80f), D2D1::ColorF(1.0f, 0.58f, 0.0f, 0.80f),
                D2D1::ColorF(1.0f, 0.82f, 0.0f, 0.80f),  D2D1::ColorF(0.20f, 0.78f, 0.35f, 0.80f),
                D2D1::ColorF(0.19f, 0.69f, 0.78f, 0.80f), D2D1::ColorF(0.0f, 0.48f, 1.0f, 0.80f),
                D2D1::ColorF(0.35f, 0.34f, 0.84f, 0.80f), D2D1::ColorF(1.0f, 0.18f, 0.57f, 0.80f),
            };
            const float cx = s * 0.5f;
            const float cy = s * 0.5f;
            for (int i = 0; i < 8; ++i) {
                const float deg = i * 45.0f;
                const float radA = deg * mathx::kPi / 180.0f;
                const float px = cx + std::cos(radA) * s * 0.135f;
                const float py = cy + std::sin(radA) * s * 0.135f;
                rt->SetTransform(D2D1::Matrix3x2F::Rotation(deg, D2D1::Point2F(px, py)));
                winrt::com_ptr<ID2D1SolidColorBrush> pb;
                rt->CreateSolidColorBrush(kPetals[i], pb.put());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), s * 0.145f, s * 0.082f), pb.get());
            }
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            break;
        }

        case MacSystemIconKind::AppStore: {
            auto blueBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                         D2D1::ColorF(0.12f, 0.72f, 0.99f, 1.0f),
                                         D2D1::ColorF(0.05f, 0.40f, 0.92f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, blueBg.get(), true);
            auto wB = MakeSolid(rt.get(), 1, 1, 1, 0.97f);
            const float sw = s * 0.068f;
            rt->DrawLine(D2D1::Point2F(s * 0.50f, s * 0.25f), D2D1::Point2F(s * 0.28f, s * 0.72f), wB.get(),
                         sw, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.50f, s * 0.25f), D2D1::Point2F(s * 0.72f, s * 0.72f), wB.get(),
                         sw, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.25f, s * 0.59f), D2D1::Point2F(s * 0.75f, s * 0.59f), wB.get(),
                         sw, roundStroke.get());
            break;
        }

        case MacSystemIconKind::Mail: {
            auto skyBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                        D2D1::ColorF(0.14f, 0.54f, 0.98f, 1.0f),
                                        D2D1::ColorF(0.32f, 0.78f, 1.0f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, skyBg.get(), true);
            auto wB = MakeSolid(rt.get(), 1, 1, 1, 0.98f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.20f, s * 0.30f, s * 0.80f, s * 0.70f), s * 0.045f,
                                  s * 0.045f),
                wB.get());
            auto foldB = MakeSolid(rt.get(), 0.16f, 0.58f, 0.98f, 0.85f);
            rt->DrawLine(D2D1::Point2F(s * 0.22f, s * 0.32f), D2D1::Point2F(s * 0.50f, s * 0.53f),
                         foldB.get(), s * 0.025f, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.78f, s * 0.32f), D2D1::Point2F(s * 0.50f, s * 0.53f),
                         foldB.get(), s * 0.025f, roundStroke.get());
            break;
        }

        case MacSystemIconKind::Camera: {
            auto metalBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                          D2D1::ColorF(0.86f, 0.88f, 0.91f, 1.0f),
                                          D2D1::ColorF(0.62f, 0.65f, 0.70f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, metalBg.get(), true);
            auto camBody = MakeSolid(rt.get(), 0.18f, 0.20f, 0.23f, 0.98f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.20f, s * 0.31f, s * 0.80f, s * 0.71f), s * 0.07f,
                                  s * 0.07f),
                camBody.get());
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.38f, s * 0.24f, s * 0.62f, s * 0.35f), s * 0.04f,
                                  s * 0.04f),
                camBody.get());
            auto lensRim = MakeSolid(rt.get(), 0.72f, 0.76f, 0.82f, 1.0f);
            auto lensGlass = MakeSolid(rt.get(), 0.08f, 0.16f, 0.32f, 1.0f);
            auto glint = MakeSolid(rt.get(), 0.35f, 0.78f, 1.0f, 0.85f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.51f), s * 0.135f, s * 0.135f),
                            lensRim.get(), s * 0.025f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.51f), s * 0.11f, s * 0.11f),
                            lensGlass.get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.46f, s * 0.47f), s * 0.032f, s * 0.032f),
                            glint.get());
            break;
        }

        case MacSystemIconKind::Screenshot: {
            auto indigoBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                           D2D1::ColorF(0.24f, 0.32f, 0.56f, 1.0f),
                                           D2D1::ColorF(0.13f, 0.18f, 0.34f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, indigoBg.get(), false);
            auto wB = MakeSolid(rt.get(), 1, 1, 1, 0.95f);
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(s * 0.25f, s * 0.25f, s * 0.75f, s * 0.75f), s * 0.05f,
                                  s * 0.05f),
                wB.get(), s * 0.028f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.25f, s * 0.25f), s * 0.038f, s * 0.038f),
                            wB.get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.75f, s * 0.75f), s * 0.038f, s * 0.038f),
                            wB.get());
            break;
        }

        case MacSystemIconKind::Clock: {
            auto darkBg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                         D2D1::ColorF(0.18f, 0.19f, 0.22f, 1.0f),
                                         D2D1::ColorF(0.10f, 0.11f, 0.13f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, darkBg.get(), false);
            auto faceB = MakeSolid(rt.get(), 0.97f, 0.98f, 1.0f, 1.0f);
            auto handB = MakeSolid(rt.get(), 0.10f, 0.11f, 0.13f, 1.0f);
            auto orgB = MakeSolid(rt.get(), 1.0f, 0.58f, 0.0f, 1.0f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.5f), s * 0.32f, s * 0.32f),
                            faceB.get());
            rt->DrawLine(D2D1::Point2F(s * 0.5f, s * 0.5f), D2D1::Point2F(s * 0.38f, s * 0.38f),
                         handB.get(), s * 0.032f, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.5f, s * 0.5f), D2D1::Point2F(s * 0.66f, s * 0.34f),
                         handB.get(), s * 0.024f, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.5f, s * 0.5f), D2D1::Point2F(s * 0.50f, s * 0.74f), orgB.get(),
                         s * 0.016f, roundStroke.get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(s * 0.5f, s * 0.5f), s * 0.028f, s * 0.028f),
                            orgB.get());
            break;
        }

        case MacSystemIconKind::DockSettings: {
            // Dock 设置：深色圆角底 + 中央齿轮
            auto bg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                     D2D1::ColorF(0.32f, 0.34f, 0.40f, 1.0f),
                                     D2D1::ColorF(0.14f, 0.16f, 0.20f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, bg.get(), false);

            const float cx = s * 0.5f;
            const float cy = s * 0.5f;
            auto gearMetal = MakeLinearGrad(rt.get(), 0, s * 0.20f, 0, s * 0.80f,
                                            D2D1::ColorF(0.97f, 0.98f, 1.0f, 1.0f),
                                            D2D1::ColorF(0.62f, 0.66f, 0.72f, 1.0f));
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * (mathx::kPi / 4.0f);
                rt->DrawLine(
                    D2D1::Point2F(cx + std::cos(a) * s * 0.21f, cy + std::sin(a) * s * 0.21f),
                    D2D1::Point2F(cx + std::cos(a) * s * 0.31f, cy + std::sin(a) * s * 0.31f),
                    gearMetal.get(), s * 0.06f, roundStroke.get());
            }
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.22f, s * 0.22f), gearMetal.get(),
                            s * 0.06f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.08f, s * 0.08f),
                            MakeSolid(rt.get(), 0.20f, 0.22f, 0.28f, 1.0f).get());
            break;
        }

        case MacSystemIconKind::Desktop: {
            // 桌面：蓝灰圆角底 + 白色显示器轮廓 + 底座
            auto bg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                     D2D1::ColorF(0.20f, 0.50f, 0.92f, 1.0f),
                                     D2D1::ColorF(0.09f, 0.28f, 0.66f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, bg.get(), false);

            auto white = MakeSolid(rt.get(), 0.98f, 0.99f, 1.0f, 1.0f);
            const float mx0 = s * 0.18f, mx1 = s * 0.82f;
            const float my0 = s * 0.24f, my1 = s * 0.68f;
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(mx0, my0, mx1, my1), s * 0.04f, s * 0.04f), white.get(),
                s * 0.045f, roundStroke.get());
            // 屏幕内小亮点
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(mx0 + s * 0.09f, my0 + s * 0.09f, mx1 - s * 0.22f,
                                              my0 + s * 0.17f),
                                  s * 0.02f, s * 0.02f),
                white.get());
            // 支架
            rt->DrawLine(D2D1::Point2F(s * 0.5f, my1), D2D1::Point2F(s * 0.5f, s * 0.78f), white.get(),
                         s * 0.045f, roundStroke.get());
            rt->DrawLine(D2D1::Point2F(s * 0.36f, s * 0.80f), D2D1::Point2F(s * 0.64f, s * 0.80f),
                         white.get(), s * 0.05f, roundStroke.get());
            break;
        }

        case MacSystemIconKind::Launchpad: {
            // 启动台：浅灰玻璃圆角底 + 3×3 青蓝色圆点（macOS Launchpad 观感）
            auto bg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                     D2D1::ColorF(0.86f, 0.90f, 0.96f, 1.0f),
                                     D2D1::ColorF(0.62f, 0.69f, 0.80f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, bg.get(), true);

            const float r = s * 0.058f;
            const float step = s * 0.165f;
            const float cx0 = s * 0.5f;
            const float cy0 = s * 0.5f;
            struct DotTint {
                float r, g, b;
            };
            // 九个圆点颜色按 macOS 启动台渐变排布（左上冷蓝 -> 右下青绿）
            const DotTint tints[9] = {
                {0.25f, 0.55f, 0.96f}, {0.22f, 0.62f, 0.94f}, {0.18f, 0.70f, 0.90f},
                {0.26f, 0.60f, 0.98f}, {0.20f, 0.68f, 0.94f}, {0.16f, 0.76f, 0.86f},
                {0.28f, 0.66f, 0.96f}, {0.18f, 0.74f, 0.90f}, {0.14f, 0.82f, 0.82f},
            };
            for (int gy = 0; gy < 3; ++gy) {
                for (int gx = 0; gx < 3; ++gx) {
                    const int idx = gy * 3 + gx;
                    const auto& t = tints[idx];
                    const float cx = cx0 + (static_cast<float>(gx) - 1.0f) * step;
                    const float cy = cy0 + (static_cast<float>(gy) - 1.0f) * step;
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r),
                                    MakeSolid(rt.get(), t.r, t.g, t.b, 1.0f).get());
                    // 圆点顶部高光，增强玻璃立体感
                    rt->FillEllipse(
                        D2D1::Ellipse(D2D1::Point2F(cx - r * 0.16f, cy - r * 0.26f), r * 0.52f, r * 0.40f),
                        MakeSolid(rt.get(), 1.0f, 1.0f, 1.0f, 0.34f).get());
                }
            }
            break;
        }

        case MacSystemIconKind::ControlCenter: {
            // 控制中心：深灰玻璃圆角底 + 两条滑杆开关（上滑杆关闭态、下滑杆开启态）
            auto bg = MakeLinearGrad(rt.get(), 0, pad, 0, s - pad,
                                     D2D1::ColorF(0.44f, 0.47f, 0.54f, 1.0f),
                                     D2D1::ColorF(0.20f, 0.22f, 0.27f, 1.0f));
            DrawSquircleShadowAndBase(rt.get(), s, bg.get(), false);

            const float x0 = s * 0.235f;
            const float x1 = s * 0.765f;
            const float trackH = s * 0.115f;

            // 上滑杆：灰色轨道 + 左侧白色把手（关闭）
            const float y1 = s * 0.375f;
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x0, y1 - trackH * 0.5f, x1, y1 + trackH * 0.5f),
                                  trackH * 0.5f, trackH * 0.5f),
                MakeSolid(rt.get(), 1.0f, 1.0f, 1.0f, 0.22f).get());
            rt->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(x0 + trackH * 0.62f, y1), trackH * 0.78f, trackH * 0.78f),
                MakeSolid(rt.get(), 0.97f, 0.98f, 1.0f, 1.0f).get());

            // 下滑杆：青蓝轨道 + 右侧白色把手（开启）
            const float y2 = s * 0.635f;
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x0, y2 - trackH * 0.5f, x1, y2 + trackH * 0.5f),
                                  trackH * 0.5f, trackH * 0.5f),
                MakeSolid(rt.get(), 0.16f, 0.74f, 0.92f, 1.0f).get());
            rt->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(x1 - trackH * 0.62f, y2), trackH * 0.78f, trackH * 0.78f),
                MakeSolid(rt.get(), 0.97f, 0.98f, 1.0f, 1.0f).get());
            break;
        }

        default:
            break;
    }

    if (FAILED(rt->EndDraw())) return {};

    IconBitmap out;
    out.width = sz;
    out.height = sz;
    out.bgra.resize(static_cast<size_t>(sz) * sz * 4);
    if (FAILED(wicBmp->CopyPixels(nullptr, static_cast<UINT>(sz * 4), static_cast<UINT>(out.bgra.size()),
                                  out.bgra.data()))) {
        return {};
    }
    return out;
}
