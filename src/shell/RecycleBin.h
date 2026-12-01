#pragma once

class RecycleBin {
public:
    RecycleBin() = default;
    RecycleBin(const RecycleBin&) = delete;
    RecycleBin& operator=(const RecycleBin&) = delete;
    ~RecycleBin();

    static bool QueryHasItems();

    void Register(HWND hwnd, UINT notifyMsg);
    void Unregister();

    // 在窗口收到 notifyMsg 时调用，必要时解锁 Shell 通知并返回状态是否改变。
    bool HandleNotify(WPARAM wParam, LPARAM lParam, bool& outHasItems);
    bool HasItems() const { return m_hasItems; }

private:
    ULONG m_notifyId = 0;
    bool m_hasItems = false;
};
