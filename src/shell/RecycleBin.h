#pragma once

class RecycleBin {
public:
    RecycleBin() = default;
    RecycleBin(const RecycleBin&) = delete;
    RecycleBin& operator=(const RecycleBin&) = delete;
    ~RecycleBin();

    static bool QueryHasItems();

    // 查询在后台线程执行，完成后 PostMessage(hwnd, queryDoneMsg, 0/1, 0)，不阻塞启动。
    void Register(HWND hwnd, UINT notifyMsg, UINT queryDoneMsg);
    void Unregister();

    // 窗口收到 notifyMsg 时调用：解锁 Shell 通知并触发一次异步重查。
    void HandleNotify(WPARAM wParam, LPARAM lParam);
    void SetHasItems(bool has) { m_hasItems = has; }
    bool HasItems() const { return m_hasItems; }

private:
    void QueryAsync();

    ULONG m_notifyId = 0;
    HWND m_hwnd = nullptr;
    UINT m_queryDoneMsg = 0;
    bool m_hasItems = false;
};
