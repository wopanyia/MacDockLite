#include "pch.h"

#include <atomic>
#include <thread>

#include "core/Log.h"
#include "shell/RecycleBin.h"

namespace {
std::atomic<bool> g_queryPending{false};
}  // namespace

RecycleBin::~RecycleBin() {
    Unregister();
}

bool RecycleBin::QueryHasItems() {
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(nullptr, &info))) return false;
    return info.i64NumItems > 0 || info.i64Size > 0;
}

void RecycleBin::QueryAsync() {
    if (!m_hwnd || !m_queryDoneMsg) return;
    if (g_queryPending.exchange(true)) return;  // 已有查询在跑，合并请求

    const HWND hwnd = m_hwnd;
    const UINT msg = m_queryDoneMsg;
    std::thread([hwnd, msg]() {
        // SHQueryRecycleBinW 在大回收站上可能耗时数秒，绝不能阻塞 UI 线程。
        const bool has = QueryHasItems();
        g_queryPending.store(false);
        PostMessageW(hwnd, msg, has ? 1 : 0, 0);
    }).detach();
}

void RecycleBin::Register(HWND hwnd, UINT notifyMsg, UINT queryDoneMsg) {
    Unregister();
    m_hwnd = hwnd;
    m_queryDoneMsg = queryDoneMsg;
    m_hasItems = false;  // 先按空渲染，后台查到结果后再刷新图标

    LPITEMIDLIST pidl = nullptr;
    if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &pidl)) && pidl) {
        SHChangeNotifyEntry entry{};
        entry.pidl = pidl;
        entry.fRecursive = TRUE;
        m_notifyId = SHChangeNotifyRegister(
            hwnd, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
            SHCNE_ALLEVENTS, notifyMsg, 1, &entry);
        CoTaskMemFree(pidl);
    }
    QueryAsync();
}

void RecycleBin::Unregister() {
    if (m_notifyId != 0) {
        SHChangeNotifyDeregister(m_notifyId);
        m_notifyId = 0;
    }
    m_hwnd = nullptr;
    m_queryDoneMsg = 0;
}

void RecycleBin::HandleNotify(WPARAM wParam, LPARAM lParam) {
    PIDLIST_ABSOLUTE* pidls = nullptr;
    LONG eventId = 0;
    if (HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wParam), static_cast<DWORD>(lParam),
                                                &pidls, &eventId)) {
        SHChangeNotification_Unlock(lock);
    }
    QueryAsync();
}
