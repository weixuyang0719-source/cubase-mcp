#pragma once
// Original MSizeCommand general constructor: raw start, length and content
// offset are parameters. No writes to an already constructed command payload.
static bool sizingMovesCommandBinary(const unsigned char*h){
 static constexpr const auto& expected = ::compat_pins::tokens.k1235;
 unsigned char actual[sizeof(expected)]={};return nativeWindowContextRead((uintptr_t)h+0x3172500,actual,sizeof(actual))&&! compat_pins::compare(actual,expected,sizeof(actual));
}
static NormalLeftPlan stageSizingMovesLeft(BridgeUnknown*g,BridgeUnknown*parent,BridgeUnknown*edit,const unsigned char*h,double requested){
 auto r=planNativeNormalLeft(g,parent,h,requested);if(!r.available)return r;
 if(!sizingMovesCommandBinary(h)||!midiNoteTimeEditModeZero(edit,h)){r.available=false;r.error="original_MSizeCommand_or_mode0_unavailable";return r;}
 r.nativeOffset=r.beforeNativeOffset; // content follows new left edge; no Normal offset compensation
 if(r.canonicalStart!=requested){r.available=false;r.error="canonical_left_edge_required";return r;}
 if(r.nativeStart==r.beforeNativeStart){r.available=false;r.error="no_change_requested";return r;}
 using Allocate=void*(*)(size_t);using Ctor=void*(*)(void*,void*,void*,double,double,double,double,bool);using Queue=void(*)(void*,void*);
 auto aggregate=normalLeftPrimary(edit,h);if(!aggregate||(uintptr_t)aggregate+0x10!=(uintptr_t)edit){if(aggregate)aggregate->release();r.available=false;r.error="retained_mode0_aggregate_required";return r;}
 void*memory=((Allocate)(h+0x4ccb324))(0x60);if(!memory){aggregate->release();r.available=false;r.error="native_command_allocation_failed";return r;}
 void*command=((Ctor)(h+0x3172500))(memory,(void*)r.target,(void*)r.owner,r.nativeStart,r.nativeLength,r.nativeOffset,-1.0,false);
 uintptr_t vt=0,target=0,owner=0;uint16_t flags=0;double ns=0,nl=0,no=0,factor=0;
 bool valid=command==memory&&readableNative(command,0x60);
 if(valid){memcpy(&vt,command,8);memcpy(&flags,(char*)command+0x20,2);memcpy(&ns,(char*)command+0x28,8);memcpy(&nl,(char*)command+0x30,8);memcpy(&no,(char*)command+0x38,8);memcpy(&factor,(char*)command+0x40,8);memcpy(&target,(char*)command+0x50,8);memcpy(&owner,(char*)command+0x58,8);}
 double bs=0,bl=0,bo=0;valid=valid&&vt==(uintptr_t)h+0x61d2110&&flags==15&&factor==-1.0&&ns==r.nativeStart&&nl==r.nativeLength&&no==r.nativeOffset&&target==r.target&&owner==r.owner&&normalLeftRawFields(g,bs,bl,bo)&&bs==r.beforeNativeStart&&bl==r.beforeNativeLength&&bo==r.beforeNativeOffset&&midiNoteTimeEditModeZero(edit,h);
 if(!valid){((BridgeUnknown*)memory)->release();aggregate->release();r.available=false;r.error="original_sizing_moves_command_payload_or_precommit_mismatch";return r;}
 r.commandFlags=flags;((Queue)(h+0x3183740))(aggregate,command);aggregate->release();r.queued=true;r.available=true;r.error=nullptr;return r;
}
