#pragma once

#include <functional>
#include <string>
#include <vector>

struct DropCallbacks {
    // 拖动经过时回调，返回期望的 OLE 拖放效果（DROPEFFECT_COPY / DROPEFFECT_MOVE / DROPEFFECT_NONE）。
    std::function<DWORD(POINT screenPt, const std::vector<std::wstring>& paths)> onDragOver;
    std::function<void()> onDragLeave;
    std::function<void(POINT screenPt, const std::vector<std::wstring>& paths)> onDrop;
};

// 封装 OLE IDropTarget，用于接收从桌面或资源管理器拖入 Dock 的文件/快捷方式/应用。
class DockDropTarget final : public IDropTarget {
public:
    explicit DockDropTarget(DropCallbacks callbacks);

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt,
                                        DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt,
                                   DWORD* pdwEffect) override;

private:
    static std::vector<std::wstring> ExtractFilePaths(IDataObject* pDataObj);

    LONG m_refCount = 1;
    DropCallbacks m_callbacks;
    std::vector<std::wstring> m_cachedPaths;
};
