#include "pch.h"

#include "core/Log.h"
#include "core/StringUtil.h"

namespace {
HANDLE g_file = INVALID_HANDLE_VALUE;
SRWLOCK g_lock = SRWLOCK_INIT;
}  // namespace

void Log::Init(const std::wstring& directory) {
    SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
    const std::wstring path = directory + L"\\macdock.log";
    g_file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Log::Write(const wchar_t* format, ...) {
    wchar_t message[1024];
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(message, _TRUNCATE, format, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1200];
    swprintf_s(line, L"[%02u:%02u:%02u.%03u] %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, message);
    OutputDebugStringW(line);

    if (g_file != INVALID_HANDLE_VALUE) {
        const std::string utf8 = Str::ToUtf8(line);
        AcquireSRWLockExclusive(&g_lock);
        DWORD written = 0;
        WriteFile(g_file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        ReleaseSRWLockExclusive(&g_lock);
    }
}
