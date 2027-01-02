#include "window.h"
#include <shlobj.h>
#include <atomic>

namespace brume {
namespace {

std::wstring droppedLink(IDataObject* data) {
    static const auto moz = RegisterClipboardFormat(L"text/x-moz-url");
    static const auto ansi = RegisterClipboardFormat(CFSTR_INETURLA);
    static const auto url = RegisterClipboardFormat(CFSTR_INETURLW);
    for (auto format : {url,moz,ansi,UINT(CF_UNICODETEXT)}) {
        FORMATETC type{CLIPFORMAT(format),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
        STGMEDIUM medium{};
        if (!format || data->GetData(&type,&medium)!=S_OK) continue;
        std::unique_ptr<STGMEDIUM,decltype(&ReleaseStgMedium)> release(&medium,ReleaseStgMedium);
        if (medium.tymed!=TYMED_HGLOBAL || !medium.hGlobal) return {};
        auto size = GlobalSize(medium.hGlobal);
        if (!size || size>64*1024) return {};
        auto* raw = GlobalLock(medium.hGlobal);
        if (!raw) return {};
        std::unique_ptr<void,decltype(&GlobalUnlock)> unlock(medium.hGlobal,GlobalUnlock);
        std::wstring link;
        if (format==ansi) {
            std::string_view text(static_cast<const char*>(raw),size);
            auto n = text.find('\0');
            if (n==text.npos) return {};
            link.resize(n);
            link.resize(MultiByteToWideChar(CP_ACP,MB_ERR_INVALID_CHARS,text.data(),int(n),link.data(),int(n)));
        } else {
            std::wstring_view text(static_cast<const wchar_t*>(raw),size/sizeof(wchar_t));
            auto n = text.find(L'\0');
            if (n==text.npos) return {};
            text = text.substr(0,n);
            if (format==moz) text = text.substr(0,text.find_first_of(L"\r\n"));
            link = text;
        }
        link.erase(link.find_last_not_of(L" \t\r\n")+1);
        link.erase(0,link.find_first_not_of(L" \t\r\n"));
        if (isWebUrl(link)) return link;
        return {};
    }
    return {};
}

}

class Window::LinkDrop final : public IDropTarget {
    std::atomic<ULONG> references{1};
    Window& owner;
    std::weak_ptr<int> life;
    bool valid = false;

    void highlight(bool show) {
        if (life.expired() || owner.linkHover==show) return;
        owner.linkHover = show;
        owner.invalidate({0,pinsY,owner.sidebar,owner.height-pinsY});
    }

    DWORD effect(POINTL point,DWORD allowed) const {
        POINT pt{point.x,point.y};
        if (!valid || life.expired() || !owner.ready || owner.minimized || owner.full || owner.inSettings() ||
            owner.tabs.size()>=maxPages || !ScreenToClient(owner.window,&pt) ||
            pt.x<0 || pt.x>=owner.sidebar*owner.scale || pt.y<pinsY*owner.scale || pt.y>=owner.height*owner.scale)
            return DROPEFFECT_NONE;
        return allowed&DROPEFFECT_COPY ? DROPEFFECT_COPY : allowed&DROPEFFECT_LINK;
    }

public:
    explicit LinkDrop(Window& window) : owner(window),life(window.lifetime) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id!=IID_IUnknown && id!=IID_IDropTarget) return E_NOINTERFACE;
        *out = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --references;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data,DWORD keys,POINTL pt,DWORD* result) override {
        if (!result || !data) return E_INVALIDARG;
        try {
            valid = !life.expired() && !droppedLink(data).empty();
            return DragOver(keys,pt,result);
        } catch (...) {
            DragLeave();
            *result = DROPEFFECT_NONE;
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD,POINTL pt,DWORD* result) override {
        if (!result) return E_INVALIDARG;
        *result = effect(pt,*result);
        highlight(*result!=DROPEFFECT_NONE);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        valid = false;
        highlight(false);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data,DWORD,POINTL pt,DWORD* result) override {
        if (!result || !data) return E_INVALIDARG;
        DWORD allowed = *result;
        *result = DROPEFFECT_NONE;
        try {
            if (effect(pt,allowed)) {
                auto url = droppedLink(data);
                auto action = effect(pt,allowed);
                if (action && !url.empty()) {
                    owner.queue([window=&owner,life=life,url=std::move(url)] {
                        if (!life.expired()) window->open({url,hostName(url)});
                    });
                    *result = action;
                }
            }
            return DragLeave();
        } catch (...) {
            DragLeave();
            return E_FAIL;
        }
    }
};

void Window::enableLinkDrop() {
    linkDrop.Attach(new LinkDrop(*this));
    if (FAILED(RegisterDragDrop(window,linkDrop.Get()))) linkDrop.Reset();
}

}
