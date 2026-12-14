// Poly Pressure shares ordinary MIDI1 event contracts; key and pressure are distinct.
// Read-only. MIDI wire semantics await actual imported-event calibration.
#include "actual_pe_bytes.inc"
struct MidiFamilyReadFields{const char*kind=nullptr;uintptr_t eventId=0;int statusBase=0,channel=-1,typedValue7=-1,typedThird=0;unsigned short typedWord=0;double typedNormalized=0;const char*error="unread";};
static bool midiFamilyReadCandidate(void*child,const unsigned char*host,MidiFamilyReadFields&out,bool includePolyPressure=true){
 out=MidiFamilyReadFields{};auto fail=[&](const char*e){out.error=e;return false;};
 if(!child||!host)return fail("null_family_event_or_image");uintptr_t a=(uintptr_t)child;if(a<0x20||a>UINTPTR_MAX-0x50)return fail("family_pointer_out_of_range");
 auto base=(unsigned char*)(a-0x20);if(!readableNative(base,0x70))return fail("family_payload_unreadable");void*mv=nullptr,*iv=nullptr,*tv=nullptr;memcpy(&mv,base,8);memcpy(&iv,base+0x20,8);memcpy(&tv,base+0x40,8);
 struct Spec{const char*name;size_t main,iter,typed,ctor,status;int statusBase;const unsigned char*ctorBytes;size_t ctorSize;const unsigned char*statusBytes;size_t statusSize;};
 const Spec specs[]={
 {"poly_pressure",0x5f3bf38,0x5f3c308,0x5f3c410,0x1bb4132,0x1bb4280,0xa0,mfpolyCtorBytes,sizeof(mfpolyCtorBytes),mfpolyStatusBytes,sizeof(mfpolyStatusBytes)},
 {"program_change",0x5f3cab8,0x5f3ce88,0x5f3cf90,0x1bb4b41,0x1bb4c20,0xc0,mfprogramCtorBytes,sizeof(mfprogramCtorBytes),mfprogramStatusBytes,sizeof(mfprogramStatusBytes)},
 {"channel_pressure",0x5f3c4f8,0x5f3c8c8,0x5f3c9d0,0x1bb46f2,0x1bb4830,0xd0,mfpressureCtorBytes,sizeof(mfpressureCtorBytes),mfpressureStatusBytes,sizeof(mfpressureStatusBytes)},
 {"pitch_bend",0x5f3d638,0x5f3da08,0x5f3db10,0x1bb5562,0x1bb56b0,0xe0,mfbendCtorBytes,sizeof(mfbendCtorBytes),mfbendStatusBytes,sizeof(mfbendStatusBytes)}};
 const Spec*s=nullptr;for(const auto&x:specs)if((includePolyPressure||x.statusBase!=0xa0)&&mv==host+x.main&&iv==host+x.iter&&tv==host+x.typed){s=&x;break;}
 if(!s)return fail("unsupported_concrete_family_vtable_triple");
 auto bytes=[host](size_t r,const unsigned char*b,size_t n){return readableNative(host+r,n)&&! compat_pins::compare(host+r,b,n);};
 // Build 48: the getter pins, typed-slot identity and constants are per CLASS, not per event: checked once per read
 // stretch and class (NativePinMemo); the per-event payload checks below are unchanged.
 static NativePinMemo classMemo[4];const int classIndex=int(s-specs);const char*classError=nullptr;
 const bool classOk=classMemo[classIndex].get(host,[&]{
 if(!bytes(s->ctor,s->ctorBytes,s->ctorSize)||!bytes(s->status,s->statusBytes,s->statusSize)||!bytes(0x1baea90,mfgetChannelBytes,sizeof(mfgetChannelBytes))||!bytes(0x1bb2250,mfgetWordBytes,sizeof(mfgetWordBytes))||!bytes(0x1bb2260,mfgetValue7Bytes,sizeof(mfgetValue7Bytes))||!bytes(0x1bb2280,mfgetThirdBytes,sizeof(mfgetThirdBytes))||!bytes(0x431be90,mfconvert7Bytes,sizeof(mfconvert7Bytes))){classError="family_getter_binary_mismatch";return false;}
 const int indices[]={3,4,6,8,10};const size_t fns[]={s->status,0x1baea90,0x1bb2250,0x1bb2260,0x1bb2280};
 for(int i=0;i<5;++i){void*f=nullptr;if(!nativePointerAt(tv,indices[i]*8,&f)||f!=host+fns[i]){classError="family_typed_slot_identity_mismatch";return false;}}
 if(!bytes(0x5eccf38,mfhalfBytes,8)||!bytes(0x5f0e960,mfscale128Bytes,8)||!bytes(0x5f0e958,mfscale126Bytes,8)){classError="family_conversion_constants_mismatch";return false;}
 return true;});
 if(!classOk)return fail(classError?classError:"family_class_binary_mismatch_memoised_in_this_read");
 unsigned char ch=0;unsigned short word=0;double norm=0;memcpy(&ch,base+0x60,1);memcpy(&word,base+0x62,2);memcpy(&norm,base+0x68,8);
 if((s->statusBase==0xa0&&word>127)||ch>15||!std::isfinite(norm)||norm<0||norm>1)return fail("family_raw_payload_out_of_range");
 int value=norm<=0.5?static_cast<int>(norm*128.0):static_cast<int>((norm-0.5)*126.0+0.5)+64;
 if(value<0||value>127)return fail("family_getter_value_out_of_range");
 out.kind=s->name;out.eventId=a;out.statusBase=s->statusBase;out.channel=ch;out.typedWord=word;out.typedNormalized=norm;out.typedValue7=value;out.typedThird=0;out.error=nullptr;return true;
}
static void emitMidiFamilyReadCandidate(FILE*f,const MidiFamilyReadFields&r,bool timeRead,double start){
 fprintf(f,"{\"event_id\":\"%llx\",\"kind\":\"%s\",\"read_only\":true,\"semantic_status\":\"SEMANTIC_CALIBRATION_PENDING\",\"midi1_status_base\":%d,\"ordinary_midi1_channel\":%d,\"display_channel\":%d,\"typed_data1_word_raw\":%u,\"typed_data2_normalized_raw\":%.17g,\"typed_getter_value7\":%d,\"typed_getter_third\":0,\"program_number\":null,\"pressure_value\":null,\"pitch_bend14\":null,\"midi2_group_read\":false,\"time_read\":%s,\"start_raw\":",(unsigned long long)r.eventId,r.kind?r.kind:"unknown",r.statusBase,r.channel,r.channel+1,(unsigned)r.typedWord,r.typedNormalized,r.typedValue7,timeRead?"true":"false");
 if(timeRead&&std::isfinite(start))fprintf(f,"%.17g",start);else fputs("null",f);
 if(r.statusBase==0xa0)fprintf(f,",\"poly_pressure_note_number\":%u,\"poly_pressure_value\":%d,\"poly_pressure_normalized\":%.17g,\"poly_pressure_scope\":\"common_family_key_and_pressure\"",(unsigned)r.typedWord,r.typedValue7,r.typedNormalized);
 fputs(",\"unit\":\"raw_seconds\",\"duration_raw\":null,\"duration_semantics\":\"point_event\",\"project_touched\":false}",f);
}
