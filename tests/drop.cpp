#include "window.h"
#include <shlobj.h>
#include <cmath>

namespace brume::test {

void check(bool good,const char* message);

namespace {

void putText(IDataObject* data,UINT format,const void* bytes,size_t size) {
    FORMATETC type{CLIPFORMAT(format),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM medium{};
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE,size);
    auto* out = GlobalLock(medium.hGlobal);
    check(out,"Allocate dragged data");
    memcpy(out,bytes,size);
    GlobalUnlock(medium.hGlobal);
    auto hr = data->SetData(&type,&medium,TRUE);
    if (FAILED(hr)) ReleaseStgMedium(&medium);
    check(SUCCEEDED(hr),"Set a drag format");
}

ComPtr<IDataObject> linkData(const std::wstring& text,UINT format = CF_UNICODETEXT) {
    ComPtr<IDataObject> data;
    check(SUCCEEDED(SHCreateDataObject(nullptr,0,nullptr,nullptr,IID_PPV_ARGS(&data))),"Create drag data");
    putText(data.Get(),format,text.c_str(),(text.size()+1)*sizeof(wchar_t));
    return data;
}

}

void checkLinkDrop(IDropTarget* target,HWND hwnd,float scale,const std::wstring& url) {
    check(target,"Register sidebar drop target");
    auto point = [&](int x,int y) {
        POINT pt{std::lround(x*scale),std::lround(y*scale)};
        check(ClientToScreen(hwnd,&pt),"Get sidebar coordinates");
        return POINTL{pt.x,pt.y};
    };
    auto inside = point(20,210), outside = point(540,210);
    auto enter = [&](IDataObject* data,DWORD allowed = DROPEFFECT_COPY) {
        check(SUCCEEDED(target->DragEnter(data,MK_LBUTTON,inside,&allowed)),"Enter the sidebar");
        return allowed;
    };
    for (auto text : {L"javascript:alert(1)",L"file:///C:/test.html",L"data:text/plain,test",
                      L"hello",L"https://a.test/\nhttps://b.test/",L"https://user@a.test/"}) {
        auto data = linkData(text);
        check(!enter(data.Get()),"Reject non-web links and arbitrary text");
        target->DragLeave();
    }
    check(!enter(linkData(url+std::wstring(35000,L'x')).Get()),"Reject oversized drag data");
    target->DragLeave();
    check(enter(linkData(L"  "+url+L"\r\n").Get())==DROPEFFECT_COPY,"Accept a plain web address");
    target->DragLeave();
    check(enter(linkData(url+L"\nTitle",RegisterClipboardFormat(L"text/x-moz-url")).Get(),DROPEFFECT_LINK)
          ==DROPEFFECT_LINK,"Accept a browser link with a title");
    target->DragLeave();
    auto legacy = linkData(L"Title");
    const char address[] = "https://example.invalid/";
    putText(legacy.Get(),RegisterClipboardFormat(CFSTR_INETURLA),address,sizeof(address));
    check(enter(legacy.Get())==DROPEFFECT_COPY,"Accept the Windows ANSI link format");
    target->DragLeave();
    auto unsafe = linkData(url);
    const wchar_t script[] = L"javascript:alert(1)";
    putText(unsafe.Get(),RegisterClipboardFormat(CFSTR_INETURLW),script,sizeof(script));
    check(!enter(unsafe.Get()),"Reject an unsafe link even when the displayed address is valid");
    target->DragLeave();
    auto logo = linkData(L"https://example.invalid/logo.png");
    putText(logo.Get(),RegisterClipboardFormat(CFSTR_INETURLW),url.c_str(),(url.size()+1)*sizeof(wchar_t));
    check(!enter(logo.Get(),DROPEFFECT_MOVE),"Never move the source");
    target->DragLeave();
    check(enter(logo.Get())==DROPEFFECT_COPY,"Accept a linked image");
    DWORD effect = DROPEFFECT_COPY;
    check(SUCCEEDED(target->DragOver(MK_LBUTTON,point(20,10),&effect)) && !effect,"Exclude the title bar");
    effect = DROPEFFECT_COPY;
    check(SUCCEEDED(target->Drop(logo.Get(),0,outside,&effect)) && !effect,"Recheck the drop coordinates");
    effect = enter(logo.Get());
    check(SUCCEEDED(target->Drop(linkData(L"javascript:alert(1)").Get(),0,inside,&effect)) && !effect,
          "Validate the final data object");
    check(enter(logo.Get())==DROPEFFECT_COPY,"Reenter the sidebar");
    effect = DROPEFFECT_COPY;
    check(SUCCEEDED(target->Drop(logo.Get(),0,inside,&effect)) && effect==DROPEFFECT_COPY,"Drop the linked image");
}

}
