#pragma once
namespace audio_event_geometry {
struct Graph;
enum class ReceiptKind{Geometry,Delete,Crossfade,Fades,Split,Properties,Duplicate};
struct Receipt{ReceiptKind kind=ReceiptKind::Geometry;uintptr_t root=0,target=0,history=0,entry=0,previous=0;std::shared_ptr<BridgeUnknown>projectPin,historyPin,entryPin,previousPin;std::shared_ptr<Graph>before,after;bool applied=false,redo=false,unowned=false,verified=false;wchar_t label[256]{};long long depthBefore=-1,depthAfter=-1;/*R59 (build 47)*/};
static Receipt receipt;
static void cleanup(const char*reason);
static void changed(uintptr_t fresh);
}
