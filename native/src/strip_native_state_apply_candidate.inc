#pragma once
// Complete PE hash and GUI-thread gate belongs to the caller. Reuse native restore caller2bdd5c0 sequence.
#ifndef STRIP_NATIVE_STATE_SET
#define STRIP_NATIVE_STATE_SET(wrapper,stream) reinterpret_cast<bool(*)(void*,void*)>((uintptr_t)GetModuleHandleW(nullptr)+0x2c032c0)(wrapper,stream)
#endif
#ifndef STRIP_NATIVE_STATE_SYNC
#define STRIP_NATIVE_STATE_SYNC(wrapper,stream) reinterpret_cast<bool(*)(void*,void*)>((uintptr_t)GetModuleHandleW(nullptr)+0x2c4bce0)(wrapper,stream)
#endif
#ifndef STRIP_NATIVE_STATE_NOTIFY
#define STRIP_NATIVE_STATE_NOTIFY(complete,method) reinterpret_cast<bool(*)(void*,bool,bool,bool)>(method)(complete,true,true,false)
#endif
// Native caller2bdb5a5 passes (true,true,true). The last flag updates the host
// parameter mirror through slot0x110 rather than forwarding begin/perform/end.
#ifndef STRIP_NATIVE_STATE_MIRROR_NOTIFY
#define STRIP_NATIVE_STATE_MIRROR_NOTIFY(complete,method) reinterpret_cast<bool(*)(void*,bool,bool,bool)>(method)(complete,true,true,true)
#endif
struct StripNativeStateApplyResult{bool hostEditGestureSuppressed=false;bool providerVerified=false,componentSubmitted=false,componentAccepted=false,controllerAccepted=false,notificationAttempted=false,notificationAccepted=false,streamComplete=false;const char*error=nullptr;};
static StripNativeStateApplyResult stripNativeStateApply(BridgeUnknown*node,const std::vector<unsigned char>&bytes,bool preferHostMirror=false){
 StripNativeStateApplyResult out;if(bytes.size()>16*1024*1024){out.error="strip_state_input_cap_exceeded";return out;}BridgeUnknown*access=nullptr,*component=nullptr;auto cleanup=[&](){if(component)component->release();if(access)access->release();};Result q=node?node->query(controllerAccessIID,(void**)&access):-1;if(q!=OK||!access){access=nullptr;out.error="strip_native_state_access_unavailable";cleanup();return out;}
 uintptr_t complete=0;bool layout=stripProcessingAccessLayout(access,complete);
 uintptr_t processing=0,controllerWrapper=0,borrowed=0,primary=0,notification=0;uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);
 bool pointers=layout&&stripOwnerRead((uintptr_t)access+0xc8,&processing,8)&&processing&&stripOwnerRead((uintptr_t)access+0xd0,&controllerWrapper,8)&&controllerWrapper&&stripOwnerRead(processing+0x28,&borrowed,8)&&borrowed&&stripOwnerRead(complete,&primary,8)&&stripOwnerRead(primary+0x588,&notification,8)&&(notification==base+0x2c1ff40||notification==base+0x34b11d0);
 if(!pointers){out.error="strip_native_state_provider_layout_unverified";cleanup();return out;}q=((BridgeUnknown*)borrowed)->query(stripComponentIID,(void**)&component);if(q!=OK||!component){component=nullptr;out.error="strip_native_state_component_QI_unavailable";cleanup();return out;}out.providerVerified=true;
 auto*stream=new StripStateStream;stream->bytes=bytes;stream->writable=false;
 out.componentSubmitted=true;out.componentAccepted=STRIP_NATIVE_STATE_SET((void*)processing,stream);
 if(out.componentAccepted&&!stream->failed){int64_t pos=0;if(stream->seek(0,0,&pos)==OK)out.controllerAccepted=STRIP_NATIVE_STATE_SYNC((void*)controllerWrapper,stream);}
 if(out.componentAccepted&&out.controllerAccepted&&!stream->failed){out.notificationAttempted=true;// Only the independently traced normal provider is enabled for this successor.
 out.hostEditGestureSuppressed=preferHostMirror&&notification==base+0x2c1ff40;
 out.notificationAccepted=out.hostEditGestureSuppressed?STRIP_NATIVE_STATE_MIRROR_NOTIFY((void*)complete,notification):STRIP_NATIVE_STATE_NOTIFY((void*)complete,notification);}
 out.streamComplete=!stream->failed&&stream->refs==1;stream->release();if(!out.componentAccepted)out.error="strip_native_component_set_rejected";else if(!out.controllerAccepted)out.error="strip_native_controller_sync_rejected";else if(!out.streamComplete)out.error="strip_native_state_stream_incomplete_or_retained";cleanup();return out;
}

// Same source-proven normal host mirror branch; no component/controller-state apply.
static StripNativeStateApplyResult stripNativeHostMirrorOnly(BridgeUnknown*node){StripNativeStateApplyResult out;BridgeUnknown*access=nullptr;if(!node||node->query(controllerAccessIID,(void**)&access)!=OK||!access){out.error="strip_mirror_access_unavailable";return out;}uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr),primary=0,notify=0,complete=0;
 bool okay=stripProcessingAccessLayout(access,complete)&&stripOwnerRead(complete,&primary,8)&&stripOwnerRead(primary+0x588,&notify,8)&&notify==b+0x2c1ff40;
 if(okay){out.providerVerified=true;out.hostEditGestureSuppressed=true;out.notificationAttempted=true;out.notificationAccepted=STRIP_NATIVE_STATE_MIRROR_NOTIFY((void*)complete,notify);}else out.error="strip_normal_host_mirror_role_unverified";access->release();return out;}
