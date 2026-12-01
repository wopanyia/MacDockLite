#include "pch.h"

#include "core/Log.h"
#include "shell/RecycleBin.h"

RecycleBin::~RecycleBin() {
    Unregister();
}

bool RecycleBin::QueryHasItems() {
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(nullptr, &info))) return false;
    return info.i64NumItems > 0 || info.i64Size > 0;
}

void RecycleBin::Register(HWND hwnd, UINT notifyMsg) {
    LOG(L"[RecycleBin] Register enter");
    Unregister();
    LOG(L"[RecycleBin] unregistered");
    m_hasItems = QueryHasItems();
    LOG(L"[RecycleBin] QueryHasItems=%d", m_hasItems ? 1 : 0);

    LPITEMIDLIST pidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &pidl)) || !pidl) {
        LOG(L"[RecycleBin] no folder idlist");
        return;
    }
    LOG(L"[RecycleBin] got pidl");

    SHChangeNotifyEntry entry{};
    entry.pidl = pidl;
    entry.fRecursive = TRUE;
    m_notifyId = SHChangeNotifyRegister(
        hwnd, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
        SHCNE_ALLEVENTS, notifyMsg, 1, &entry);
    LOG(L"[RecycleBin] SHChangeNotifyRegister id=%u", m_notifyId);
    CoTaskMemFree(pidl);
}

void RecycleBin::Unregister() {
    if (m_notifyId != 0) {
        SHChangeNotifyDeregister(m_notifyId);
        m_notifyId = 0;
    }
}

bool RecycleBin::HandleNotify(WPARAM wParam, LPARAM lParam, bool& outHasItems) {
    PIDLIST_ABSOLUTE* pidls = nullptr;
    LONG eventId = 0;
    if (HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wParam), static_cast<DWORD>(lParam),
                                                &pidls, &eventId)) {
        SHChangeNotification_Unlock(lock);
    }

    const bool current = QueryHasItems();
    outHasItems = current;
    if (current != m_hasItems) {
        m_hasItems = current;
        return true;
    }
    return false;
}
