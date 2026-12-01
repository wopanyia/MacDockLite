#include "pch.h"

#include "app/App.h"
#include "core/Log.h"
#include "shell/TaskbarController.h"

namespace {

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    // 崩溃时务必把被隐藏的系统任务栏还回去，避免用户"桌面没了任务栏"。
    if (ep && ep->ExceptionRecord) {
        LOG(L"!!! UNHANDLED EXCEPTION code=0x%08X addr=%p flags=0x%08X",
            static_cast<unsigned>(ep->ExceptionRecord->ExceptionCode),
            ep->ExceptionRecord->ExceptionAddress, static_cast<unsigned>(ep->ExceptionRecord->ExceptionFlags));
        if (ep->ExceptionRecord->NumberParameters > 1) {
            LOG(L"    param0=0x%p param1=0x%p",
                reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[0]),
                reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]));
        }
    }
    TaskbarController::EmergencyRestoreTaskbar();
    LOG(L"!!! after emergency taskbar restore");
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    // 单实例保护（允许通过环境变量指定隔离测试实例）。
    wchar_t mutexName[128] = L"Local\\MacDockLiteSingleInstanceMutex";
    wchar_t customMutex[64]{};
    if (GetEnvironmentVariableW(L"MACDOCK_INSTANCE_TAG", customMutex, ARRAYSIZE(customMutex)) > 0) {
        swprintf_s(mutexName, L"Local\\MacDockLiteSingleInstanceMutex_%s", customMutex);
    }

    HANDLE singleMutex = CreateMutexW(nullptr, TRUE, mutexName);
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleMutex);
        return 0;
    }

    SetUnhandledExceptionFilter(&CrashFilter);

    const HRESULT oleHr = OleInitialize(nullptr);
    if (FAILED(oleHr)) {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    }

    int exitCode = 0;
    try {
        App app;
        exitCode = app.Run(hInst);
    } catch (const winrt::hresult_error& e) {
        LOG(L"Fatal WinRT error 0x%08X: %s", static_cast<unsigned>(e.code().value), e.message().c_str());
        MessageBoxW(nullptr, e.message().c_str(), L"MacDock Lite 启动失败", MB_ICONERROR | MB_OK);
        exitCode = 1;
    } catch (const std::exception& e) {
        LOG(L"Fatal exception: %S", e.what());
        MessageBoxA(nullptr, e.what(), "MacDock Lite 启动失败", MB_ICONERROR | MB_OK);
        exitCode = 1;
    }

    TaskbarController::EmergencyRestoreTaskbar();
    if (SUCCEEDED(oleHr)) OleUninitialize();
    if (singleMutex) CloseHandle(singleMutex);
    return exitCode;
}
