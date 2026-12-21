#include "browser.h"
#include <wincrypt.h>
#include <yyjson.h>
#include <tuple>

namespace brume {
namespace {
std::wstring label(yyjson_val* state,const char* key) {
    auto value = yyjson_obj_get(state,key);
    if (!yyjson_is_str(value) || yyjson_get_len(value)>800) return {};
    wchar_t text[320];
    int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,yyjson_get_str(value),int(yyjson_get_len(value)),text,320);
    for (int i=0;i<n;++i) if (text[i]<32) text[i] = L' ';
    return {text,size_t(n)};
}

int number(yyjson_val* state,const char* key,int limit) {
    auto value = yyjson_obj_get(state,key);
    auto n = yyjson_get_sint(value);
    return yyjson_is_int(value) && n>=0 && n<=limit ? int(n) : -1;
}

Icon artwork(std::wstring_view data) {
    bool album = data.starts_with(L"album:");
    if (album) data.remove_prefix(6);
    int width = album ? 96 : 128, height = album ? 96 : 72;
    BYTE pixels[128*72*4];
    DWORD length = sizeof(pixels);
    if (data.size()!=sizeof(pixels)*4/3 ||
        !CryptStringToBinaryW(data.data(),DWORD(data.size()),CRYPT_STRING_BASE64,pixels,&length,nullptr,nullptr) ||
        length!=sizeof(pixels)) return {};
    auto image = std::make_shared<Gdiplus::Bitmap>(width,height,PixelFormat32bppARGB);
    Gdiplus::Rect area(0,0,width,height);
    Gdiplus::BitmapData target{};
    if (image->LockBits(&area,Gdiplus::ImageLockModeWrite,PixelFormat32bppARGB,&target)!=Gdiplus::Ok) return {};
    for (int y=0;y<height;++y) {
        auto* row = static_cast<BYTE*>(target.Scan0)+y*target.Stride;
        auto* source = pixels+y*width*4;
        for (int x=0;x<width*4;x+=4) {
            row[x] = source[x+2];
            row[x+1] = source[x+1];
            row[x+2] = source[x];
            row[x+3] = 255;
        }
    }
    image->UnlockBits(&target);
    return image;
}
}

std::wstring pageScript(int resourceId) {
    auto resource = FindResource(nullptr,MAKEINTRESOURCE(resourceId),RT_RCDATA);
    auto bytes = static_cast<const char*>(LockResource(LoadResource(nullptr,resource)));
    if (!bytes) return {};
    return std::wstring(bytes,bytes+SizeofResource(nullptr,resource));
}

int Browser::playingTab(int primary) const {
    int selected = -1;
    if (primary>=0 && tabs[primary]->media.pausedAt) return -1;
    for (int i=0;i<int(tabs.size());++i) {
        const auto& media = tabs[i]->media;
        if (i==primary || !media.visible() || !tabs[i]->web) continue;
        if (primary<0 ? media.previewOnly : bool(media.pausedAt)) continue;
        auto rank = [&](const MediaSession& m) {
            return std::tuple{!m.pausedAt,primary<0 ? m.audioOnly : !m.audioOnly,m.order};
        };
        if (selected<0 || rank(media)>rank(tabs[selected]->media)) selected = i;
    }
    return selected;
}

void Browser::mediaMessage(Tab& tab,std::wstring_view data) {
    auto& media = tab.media;
    auto now = GetTickCount64();
    if (data.starts_with(L"artwork:")) {
        if (!media.visible()) return;
        if (data==L"artwork:loading") {
            media.artworkUntil = now+5000;
            media.preview.reset();
        } else {
            if (data==L"artwork:clear") media.preview.reset();
            else if (auto picture = artwork(data.substr(8))) media.preview = std::move(picture);
            else return;
            media.artworkUntil = 0;
        }
        return mediaChanged(tab,true);
    }
    if (data==L"media:blocked") return notify(L"Reprends la lecture depuis la page");
    if (data==L"media:end") {
        if (media.music && media.visible() && (!media.queue.empty() || media.queueUntil)) {
            if (!media.queueUntil) media.queueUntil = now+3500;
            media.interrupted = true;
            return mediaChanged(tab,true);
        }
        media = {};
        scheduleEco(tab);
        return mediaChanged(tab,true);
    }
    if (data.size()>2*1024*1024) return;
    data.remove_prefix(6);
    std::string json(data.size()*3,'\0');
    int n = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,data.data(),int(data.size()),json.data(),int(json.size()),nullptr,nullptr);
    if (!n) return;
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(yyjson_read(json.data(),n,0),yyjson_doc_free);
    if (!doc) return;
    auto state = yyjson_doc_get_root(doc.get());
    auto paused = yyjson_obj_get(state,"paused");
    if (!yyjson_is_bool(paused) || (!media.order && yyjson_is_true(paused))) return;
    auto title = label(state,"title"), artist = label(state,"artist");
    bool audioOnly = yyjson_is_true(yyjson_obj_get(state,"audioOnly"));
    bool previewOnly = yyjson_is_true(yyjson_obj_get(state,"previewOnly"));
    bool changed = title!=media.title || artist!=media.artist ||
                   audioOnly!=media.audioOnly || previewOnly!=media.previewOnly;
    media.audioOnly = audioOnly;
    media.previewOnly = previewOnly;
    bool transition = bool(media.pausedAt)!=yyjson_is_true(paused);
    if (!media.order || (transition && !yyjson_is_true(paused))) {
        media.order = ++mediaOrder;
        media.dismissed = false;
        changed = true;
    }
    if (changed) {
        media.headerUntil = media.moreUntil = 0;
        media.rampSteps = 0;
        media.pendingUntil = 0;
    }
    if (transition) media.pausedAt = yyjson_is_true(paused) ? GetTickCount64() : 0;
    media.title = std::move(title);
    media.artist = std::move(artist);
    int volume = number(state,"volume",100);
    if (GetTickCount64()<media.pendingUntil && number(state,"revision",INT_MAX)!=media.revision)
        volume = media.volume;
    else media.pendingUntil = 0;
    auto tracks = yyjson_obj_get(state,"queue");
    int version = number(state,"queueVersion",INT_MAX);
    bool openQueue = yyjson_is_true(yyjson_obj_get(state,"openQueue"));
    bool queueChanged = media.interrupted || media.openQueue!=openQueue;
    media.openQueue = openQueue;
    if (yyjson_is_true(yyjson_obj_get(state,"music")) && !media.music) {
        media.music = true;
        if (!openQueue) media.queueUntil = now+3500;
        queueChanged = true;
    }
    bool resuming = media.interrupted || (media.queue.empty() && yyjson_arr_size(tracks));
    if (yyjson_is_arr(tracks) && version>=0 &&
        (version>media.queueVersion || (resuming && version==media.queueVersion))) {
        std::vector<MediaSession::Track> incoming;
        size_t i,count;
        yyjson_val* item;
        yyjson_arr_foreach(tracks,i,count,item) {
            auto name = label(item,"title");
            if (name.empty()) break;
            incoming.push_back({std::move(name),label(item,"artist")});
        }
        media.queueVersion = version;
        media.moreUntil = 0;
        if (incoming.empty() && (!media.queue.empty() || !yyjson_is_true(yyjson_obj_get(state,"queueReady")))) {
            if (!media.queueUntil) media.queueUntil = now+2500;
        } else {
            int current = number(state,"playingIndex",int(incoming.size())-1);
            auto playlist = label(state,"playlist");
            if (current!=media.playingIndex) media.headerUntil = 0;
            if (current!=media.playingIndex || media.playlist!=playlist || media.queue.empty()) {
                bool prepended = current>media.playingIndex && media.playingIndex>=0 &&
                    media.playlist==playlist && incoming.size()>media.queue.size() &&
                    media.queue[media.playingIndex]==incoming[current];
                media.queueTop = prepended ? media.queueTop+current-media.playingIndex : current+1;
            }
            media.playingIndex = current;
            media.playlist = std::move(playlist);
            media.queue = std::move(incoming);
            media.queueUntil = 0;
        }
        queueChanged = true;
    }
    media.interrupted = false;
    if (media.queueUntil && volume<0) volume = media.volume;
    bool previous = yyjson_is_true(yyjson_obj_get(state,"previous"));
    bool next = yyjson_is_true(yyjson_obj_get(state,"next"));
    int timeline = number(state,"timeline",INT_MAX);
    media.duration = number(state,"duration",INT_MAX);
    bool seekable = timeline>=0 && media.duration>0 && yyjson_is_true(yyjson_obj_get(state,"seekable"));
    bool controls = previous!=media.previous || next!=media.next || (media.volume<0)!=(volume<0) ||
                    seekable!=media.seekable || timeline!=media.timeline;
    if (timeline!=media.timeline || now>=media.seekUntil || number(state,"seekRevision",INT_MAX)==media.seekRevision) {
        media.progress = number(state,"progress",1000);
        media.seekUntil = 0;
    }
    media.timeline = timeline;
    media.seekable = seekable;
    media.volume = volume;
    media.previous = previous;
    media.next = next;
    if (transition || changed) scheduleEco(tab);
    mediaChanged(tab,transition || controls || changed || queueChanged);
}
}
