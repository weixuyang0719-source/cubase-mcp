// Independent candidate; caller owns fresh Part/event/aggregate and complete before/queued/after/Undo policy.
#include "midi_note_release_command_binary.inc"
static bool stageMidiNoteReleaseNormalized(BridgeUnknown*note,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*host,double normalized,const char**error){
 auto refuse=[error](const char*e){if(error)*error=e;return false;};if(!note||!context||!edit)return refuse("non_null_note_release_context_edit_required");if(!std::isfinite(normalized)||normalized<0||normalized>1)return refuse("release_normalized_out_of_range");
 MidiEventChannelFields fields;if(!midiEventChannelFields(note,host,fields)||!fields.note)return refuse("release_requires_stored_note");if(!midiNoteReleaseCommandBinary(host))return refuse("unsupported_native_release_command_binary");if(!midiNoteTimeEditModeZero(edit,host)||!midiEventValueContext(context,host))return refuse("release_requires_mode0_mcontext");
 unsigned char uid[16];memcpy(uid,host+0x7794438,16);BridgeUnknown*ep=nullptr;BridgeUnknown*cp=nullptr;auto er=edit->query(uid,(void**)&ep);auto cr=context->query(uid,(void**)&cp);
 auto release=[&](){if(cp)cp->release();if(ep)ep->release();};if(er!=OK||cr!=OK||!ep||!cp){release();return refuse("release_primary_context_query_failed");}
 void*ev=nullptr,*cv=nullptr;void*owner=nullptr;int mode=-1;bool valid=(uintptr_t)ep+0x10==(uintptr_t)edit&&nativePointerAt(ep,0,&ev)&&ev==host+0x61d3b68&&nativePointerAt(cp,0,&cv)&&cv==host+0x61d4d78&&readableNative((char*)ep+0x20,4)&&nativePointerAt(cp,0x30,&owner)&&owner;
 if(valid)memcpy(&mode,(char*)ep+0x20,4);if(!valid||mode!=0){release();return refuse("release_primary_owner_or_mode_identity_failed");}
 // Same host allocator and actual constructor used at the four original UI call sites.
 using Allocate=void*(*)(size_t);using Construct=void*(*)(void*,void*,void*,int,double);using Enqueue=void(*)(void*,void*);
 void*memory=((Allocate)(host+0x4ccb324))(0x48);if(!memory){release();return refuse("release_native_command_allocation_failed");}
 void*command=((Construct)(host+0x1a30ae0))(memory,(void*)((uintptr_t)note-0x20),owner,1,normalized);
 ((Enqueue)(host+0x3183740))(ep,command);release();if(error)*error=nullptr;return true;
}

