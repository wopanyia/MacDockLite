cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)

# 使用内嵌调试信息（/Z7）替代独立 PDB（/Zi /FS），避免 mspdbsrv 冲突且加速 Ninja 并行编译
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
set(CMAKE_CXX_FLAGS_INIT "/utf-8")

project(MacDockLite VERSION 1.0.0 LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "MacDock Lite 需要 MSVC 工具链（Visual Studio 2022 Build Tools）")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 静态 CRT：输出零依赖的单文件 exe
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

file(GLOB_RECURSE MACDOCK_LITE_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/*.cpp)

add_executable(MacDockLite WIN32
    ${MACDOCK_LITE_SOURCES}
    res/MacDock.rc
    res/app.manifest)

target_include_directories(MacDockLite PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/res)
target_precompile_headers(MacDockLite PRIVATE ${CMAKE_SOURCE_DIR}/src/pch.h)

target_compile_definitions(MacDockLite PRIVATE
    UNICODE _UNICODE NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A00000B)

target_compile_options(MacDockLite PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /utf-8 /bigobj /Zc:__cplusplus /EHsc /wd4100>
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:/O2 /GL /Gw /Gy>)

target_link_options(MacDockLite PRIVATE
    $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>)

target_link_libraries(MacDockLite PRIVATE
    d3d11 dxgi dxguid d2d1 dwrite dwmapi shcore shlwapi shell32
    ole32 oleaut32 uuid user32 gdi32 advapi32 windowscodecs propsys
    comdlg32 CoreMessaging windowsapp wbemuuid oleacc
    # 控制中心：WLAN 网络列表与连接、DDC/CI 外接屏亮度、网卡状态、UIA 找托盘溢出按钮
    wlanapi dxva2 iphlpapi uiautomationcore)
