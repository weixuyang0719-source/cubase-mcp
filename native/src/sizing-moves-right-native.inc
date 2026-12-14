#pragma once
// Exact original right Sizing Moves Contents ctor. It delegates raw length
// mapping to3128920 and adjusts offset in the original Part descriptor domain.
static bool sizingMovesRightBinary(const unsigned char*h){ {static constexpr const auto& expected = ::compat_pins::tokens.k1236;unsigned char actual[sizeof(expected)]={};if(!nativeWindowContextRead((uintptr_t)h+0x3173010,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1237;unsigned char actual[sizeof(expected)]={};if(!nativeWindowContextRead((uintptr_t)h+0x3172c90,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1238;unsigned char actual[sizeof(expected)]={};if(!nativeWindowContextRead((uintptr_t)h+0x3173150,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}return true;}
static bool sizingMovesRightPayload(void*cmd,NormalLeftPlan&r,const unsigned char*h){
 if(!readableNative(cmd,0x60))return false;uintptr_t vt=0;double factor=0;memcpy(&vt,cmd,8);memcpy(&r.commandFlags,(char*)cmd+0x20,2);memcpy(&r.nativeStart,(char*)cmd+0x28,8);memcpy(&r.nativeLength,(char*)cmd+0x30,8);memcpy(&r.nativeOffset,(char*)cmd+0x38,8);memcpy(&factor,(char*)cmd+0x40,8);memcpy(&r.target,(char*)cmd+0x50,8);memcpy(&r.owner,(char*)cmd+0x58,8);
 return vt==(uintptr_t)h+0x61d2650&&r.commandFlags==13&&factor==-1&&std::isfinite(r.nativeStart)&&std::isfinite(r.nativeLength)&&r.nativeLength>0&&std::isfinite(r.nativeOffset);
}
static NormalLeftPlan planSizingMovesRight(BridgeUnknown*g,BridgeUnknown*parent,const unsigned char*h,double requested){
 NormalLeftPlan r;r.requested=requested;if(!std::isfinite(requested)||requested<0||requested>1000000||!sizingMovesRightBinary(h)||!normalLeftProfile(h)||!midiPartConcreteRole(g,h)||!midiPartConcreteLayout(h)){r.error="supported_right_sizing_moves_binary_and_position_required";return r;}
 auto probe=probeMidiTimeContext(parent,h);auto pc=normalLeftPrimary(parent,h);auto done=[&](){if(pc)pc->release();};
 if(probe.error||!pc||(uintptr_t)pc!=probe.primary_id||!normalLeftRawFields(g,r.beforeNativeStart,r.beforeNativeLength,r.beforeNativeOffset)){r.error="fresh_formal_parent_and_raw_geometry_required";done();return r;}
 using From=double(*)(void*,double);using Get=double(*)(void*,void*);using Ctor=void*(*)(void*,void*,void*,double);using Dtor=void(*)(void*);
 void*main=(void*)((uintptr_t)g-0x20);r.targetNativeStart=((From)(h+0x3187110))(pc,requested);r.canonicalStart=((From)(h+0x3186fe0))(pc,r.targetNativeStart);r.beforeCanonicalEnd=((Get)(h+0x31882c0))(pc,main);r.beforeContentOrigin=((Get)(h+0x3188610))(pc,main);
 if(!std::isfinite(r.targetNativeStart)||!std::isfinite(r.canonicalStart)||r.canonicalStart<=slot<Get>(g,20)(g,parent)){r.error="positive_right_sizing_span_required";done();return r;}
 alignas(16)unsigned char command[0x60]={};((Ctor)(h+0x3173010))(command,main,pc,r.targetNativeStart);r.constructed=true;bool valid=sizingMovesRightPayload(command,r,h);((Dtor)(h+0x3173150))(command);
 double bs=0,bl=0,bo=0;r.partMetadataUnchanged=normalLeftRawFields(g,bs,bl,bo)&&bs==r.beforeNativeStart&&bl==r.beforeNativeLength&&bo==r.beforeNativeOffset;
 valid=valid&&r.target==(uintptr_t)main&&r.owner==probe.owner_id&&r.nativeStart==r.beforeNativeStart&&r.partMetadataUnchanged;done();r.available=valid;r.error=valid?nullptr:"original_right_sizing_payload_identity_or_unchanged_before_failed";return r;
}
static NormalLeftPlan stageSizingMovesRight(BridgeUnknown*g,BridgeUnknown*parent,BridgeUnknown*edit,const unsigned char*h,double requested){
 auto r=planSizingMovesRight(g,parent,h,requested);if(!r.available)return r;if(r.canonicalStart!=requested||!midiNoteTimeEditModeZero(edit,h)){r.available=false;r.error="canonical_right_edge_and_mode0_required";return r;}
 if(r.nativeLength==r.beforeNativeLength&&r.nativeOffset==r.beforeNativeOffset){r.available=false;r.error="no_change_requested";return r;}
 auto pc=normalLeftPrimary(parent,h),aggregate=normalLeftPrimary(edit,h);auto done=[&](){if(pc)pc->release();if(aggregate)aggregate->release();};if(!pc||!aggregate||(uintptr_t)aggregate+0x10!=(uintptr_t)edit){r.available=false;r.error="retained_right_sizing_interfaces_required";done();return r;}
 using Allocate=void*(*)(size_t);using Ctor=void*(*)(void*,void*,void*,double);using Queue=void(*)(void*,void*);
 auto memory=((Allocate)(h+0x4ccb324))(0x60);if(!memory){r.available=false;r.error="native_command_allocation_failed";done();return r;}
 auto command=((Ctor)(h+0x3173010))(memory,(void*)r.target,pc,r.targetNativeStart);NormalLeftPlan check;bool valid=command==memory&&sizingMovesRightPayload(command,check,h)&&check.commandFlags==r.commandFlags&&check.target==r.target&&check.owner==r.owner&&check.nativeStart==r.nativeStart&&check.nativeLength==r.nativeLength&&check.nativeOffset==r.nativeOffset;
 double bs=0,bl=0,bo=0;valid=valid&&normalLeftRawFields(g,bs,bl,bo)&&bs==r.beforeNativeStart&&bl==r.beforeNativeLength&&bo==r.beforeNativeOffset&&midiNoteTimeEditModeZero(edit,h);
 if(!valid){((BridgeUnknown*)memory)->release();r.available=false;r.error="original_right_sizing_command_plan_or_before_changed";done();return r;}
 ((Queue)(h+0x3183740))(aggregate,command);r.queued=true;r.error=nullptr;done();return r;
}
