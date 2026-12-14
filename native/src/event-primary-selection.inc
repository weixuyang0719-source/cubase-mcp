#include "event-primary-selection.hpp"
static bool eventPrimarySelectionBinary(const unsigned char*h){
 static constexpr const auto& getter = ::compat_pins::tokens.k204;
 static constexpr const auto& setter = ::compat_pins::tokens.k205;
 return midiNoteRawLayout(h)&&midiControllerRawLayout(h)&&readableNative(h+0x31a5bb0,sizeof(getter))&&! compat_pins::compare(h+0x31a5bb0,getter,sizeof(getter))&&readableNative(h+0x31a5b90,sizeof(setter))&&! compat_pins::compare(h+0x31a5b90,setter,sizeof(setter));
}
static MidiNoteRead partSelectionBefore,partSelectionAfter;
static void inspectPartEventSelection(FILE*f,const char*argument){
 MidiNoteReadArgument req;if(!argument||!midiNoteReadArgument(argument,&req)||!req.hasPartPath||req.hasPitchFilter){controlError(f,"explicit_fresh_part_path_required");return;}
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);if(!eventPrimarySelectionBinary(h)){controlError(f,"unsupported_event_primary_selection_binary");return;}auto project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
 MidiCensusFind find;GrowArray<BridgeUnknown*> refs;   // build 45: heap (was 512 on the stack)
auto cleanup=[&]{for(auto r:refs)if(r)r->release();releaseMidiCensusFind(find);project->release();};
 if(!midiNoteTimeResolve(project,req,find)){controlError(f,"fresh_part_path_resolution_failed");cleanup();return;}partSelectionBefore=MidiNoteRead{};if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,partSelectionBefore)){controlError(f,"fresh_part_snapshot_failed");cleanup();return;}
 unsigned char iid[16];memcpy(iid,h+0x7794438,16);GrowArray<EventPrimarySelectionRead> before,after;int known=0,selected=0,unknown=0;
 auto callGetter=[](uintptr_t primary,uintptr_t method,bool&value){value=((bool(__fastcall*)(void*))method)((void*)primary);return true;};
 for(int i=0;i<partSelectionBefore.count;++i){auto&r=partSelectionBefore.rows[i];int role=r.vtableMatchesNoteClass&&r.valuesRead?2:r.isController&&r.controllerValuesRead?3:0;if(((BridgeUnknown*)r.eventId)->query(iid,(void**)&refs[i])!=OK||!refs[i]){controlError(f,"fresh_child_primary_qi_failed");cleanup();return;}if(readTypedEventPrimarySelection((uintptr_t)h,(uintptr_t)refs[i],r.eventId,role,nativeWindowContextRead,callGetter,before[i])){++known;if(before[i].selected)++selected;}else if(before[i].qualificationRequired){controlError(f,before[i].error);cleanup();return;}else ++unknown;}
 partSelectionAfter=MidiNoteRead{};auto fresh=currentProjectOwned();bool stable=fresh&&fresh==project&&midiNoteTimeSnapshot(project,(uintptr_t)find.event,partSelectionAfter)&&midiNoteTimeEqual(partSelectionBefore,partSelectionAfter);if(fresh)fresh->release();
 for(int i=0;stable&&i<partSelectionBefore.count;++i){auto&r=partSelectionBefore.rows[i];int role=r.vtableMatchesNoteClass&&r.valuesRead?2:r.isController&&r.controllerValuesRead?3:0;readTypedEventPrimarySelection((uintptr_t)h,(uintptr_t)refs[i],r.eventId,role,nativeWindowContextRead,callGetter,after[i]);
  stable=(!after[i].qualificationRequired||after[i].known)&&after[i].formalFamily==before[i].formalFamily&&after[i].known==before[i].known&&(!after[i].known||after[i].selected==before[i].selected);}
 if(!stable){controlError(f,"part_or_native_selection_changed_during_read");cleanup();return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"selection_scope\":\"fresh_explicit_part_native_event_primary\",\"current_editor_selection_acquired\":false,\"current_zone_focus_verified\":false,\"part_id\":\"%llx\",\"child_count\":%d,\"selection_known_count\":%d,\"selection_unknown_count\":%d,\"selected_known_count\":%d,\"part_selection_complete\":%s,\"native_setters_called\":0,\"rows\":[",(unsigned long long)(uintptr_t)find.event,partSelectionBefore.count,known,unknown,selected,unknown?"false":"true");
 for(int i=0;i<partSelectionBefore.count;++i){if(i)fputc(',',f);auto&s=before[i];fprintf(f,"{\"event_id\":\"%llx\",\"primary_token\":\"%llx\",\"selected_known\":%s,\"selected\":",(unsigned long long)s.generic,(unsigned long long)s.primary,s.known?"true":"false");fputs(s.known?(s.selected?"true":"false"):"null",f);fputs(",\"error\":",f);jsonString(f,s.error);fputc('}',f);}fputs("]}",f);cleanup();
}
