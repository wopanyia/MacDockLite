#pragma once

// MacDock Lite 预编译头：只保留程序坞必需的系统 / WinRT / STL 头。

#ifndef NOMINMAX
#define NOMINMAX
#endif

// ---- Win32 ----
// winsock2.h 必须先于 windows.h：否则 windows.h 会拉入老的 winsock.h，
// 而 GetAdaptersAddresses / WlanOpenHandle 这条链路需要 winsock2。
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <unknwn.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellscalingapi.h>
#include <commoncontrols.h>
#include <winioctl.h>
#include <propsys.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <appmodel.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <commdlg.h>
#include <dwmapi.h>

// ---- Graphics ----
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <d2d1_3.h>
#include <d2d1effects.h>
#include <d2d1helper.h>
#include <dwrite_3.h>

// ---- WinRT / Composition ----
#include <DispatcherQueue.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <windows.graphics.effects.interop.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <windows.ui.composition.interop.h>

// ---- STL ----
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace wuc = winrt::Windows::UI::Composition;
namespace wf = winrt::Windows::Foundation;
namespace wfn = winrt::Windows::Foundation::Numerics;
