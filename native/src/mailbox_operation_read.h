#pragma once
// Generic mailbox scanner. A full buffer is never a valid truncated prefix.
// Retains parsed request ID so the normal publisher can send an explicit refusal.
#include <ctype.h>
template<size_t Capacity>static int bridgeReadOperation(FILE*request,unsigned long long&id,char(&op)[Capacity],bool&overflow){
 static_assert(Capacity>=2,"operation buffer needs payload and NUL");overflow=false;op[0]=0;
 if(fscanf_s(request,"%llu",&id)!=1)return 0;int ch=fgetc(request);while(ch!=EOF&&isspace((unsigned char)ch))ch=fgetc(request);if(ch==EOF)return 1;
 size_t used=0;for(;ch!=EOF&&!isspace((unsigned char)ch);ch=fgetc(request)){
  if(ch==0||used+1>=Capacity){overflow=true;op[used]=0;return 2;}op[used++]=(char)ch;
 }op[used]=0;
 while(ch!=EOF){if(!isspace((unsigned char)ch)){overflow=true;break;}ch=fgetc(request);}return 2;
}

// The mailbox already atomically publishes a complete request file. This one
// variable-length family operation consumes that file directly; it has no
// second upload, staging session, partial write, or new request identity.
// Other operations retain the existing fixed-buffer capacity exactly.
#include <string>
#include <new>
#include <stdexcept>
#include <cstring>
#include "bridge-collection-ceiling.hpp"
// Build 45 (owner rule: the bridge's limits must not exceed Cubase's own): the operations whose parsers were made
// dynamic (any item count in one request, one History entry) are read without the fixed buffer, up to the named
// wire ceiling (kWireBytes, was 1 MiB for the three Deploy 34/35 prefixes). Each listed parser walks its input by
// pointer / std::string and holds no fixed-size copy of the variable section (checked for build 45).
// Build 46 decision: every other op keeps the 8 KiB read. Those ops take one fixed-shape item (no list), the read
// refuses an over-long request by name (overflow -> explicit refusal, never a cut request), and their parsers were
// written against that bound; lifting it for all ~600 parsers is not provable by scan (local loops copying into
// fixed arrays are not visible to it). The six parsers that cut an argument silently now refuse it (build 46).
static const char* const kBridgeDynamicWirePrefixes[]={
 "edit_midi_family_values_batch:","transaction:","apply_to_set:","read_batch:",
 "edit_midi_notes_batch:","edit_midi_notes_batch_native_planned:","edit_midi_part_content:","delete_existing_part_events:",
 "insert_into_existing_midi_part:","insert_midi_family_into_existing_part:","insert_midi_notes:","insert_midi_cc:",
 "create_tracks:","set_editor_event_selection:","edit_linked_midi_event_fields:","edit_linked_midi_event_times:",
 "edit_linked_note_cc_values:","edit_linked_note_mute:","edit_piano_note_trim:","inspect_midi_native_coordinates:",
 "edit_native_note_expression_point_collection:","glue_midi_parts:","edit_midi_family_fields:","edit_native_note_expression_values:",
 "edit_native_note_expression_point_fields:","initialize_native_note_expression_storage:","initialize_native_note_expression_storage_multi:",
 "inspect_instrument_note_expression_values:","inspect_native_note_expression_time_qualification:","inspect_project_native_coordinates:",   // build 46
 "read_midi_parts:","edit_midi_part_events:","set_midi_parts_layer:",   // build 51 (R78: set_midi_parts_layer was on the 8 KiB read)
 // build 53 (B7): the three automation point writers (their parsers already take the wire/item ceiling since 52/52.1;
 // only the mailbox read still cut them at the fixed 8 KiB buffer, ~200 points per call)
 "edit_existing_automation_points:","edit_plugin_automation_points:","preview_plugin_automation_points:","edit_channel_automation_points:",
 "preview_channel_automation_points:",
 "query_positions_bars_beats:",   // build 54 (item 2): a position list
 "set_plugin_parameters:",   // build 56 (R98): entry list; parse()/parseInstrument() walk std::string, no fixed copy
 "inspect_existing_automation_points_batch:",   // build 59: owner list; apbParseV12 walks pointers into std::vector, no fixed copy
};
static bool bridgeDynamicWirePrefix(const std::string&op){for(const char*p:kBridgeDynamicWirePrefixes){const size_t n=strlen(p);if(op.size()==n&&! compat_pins::compare(op.data(),p,n))return true;}return false;}
template<size_t Capacity>static int bridgeReadOperationDynamic(FILE*request,unsigned long long&id,std::string&op,bool&overflow,const char*&error,unsigned long long consumed=0){
 static_assert(Capacity>=2,"operation buffer needs payload and NUL");overflow=false;error=nullptr;op.clear();
 if(fscanf_s(request,"%llu",&id)!=1)return 0;
 // This stream is opened for one UI pickup only. A consumed request cannot
 // run again. Do not allocate for its body even while waiting for a new id.
 if(consumed&&id&&id<=consumed)return 2;
 int ch=_fgetc_nolock(request);while(ch!=EOF&&isspace((unsigned char)ch))ch=_fgetc_nolock(request);if(ch==EOF)return 1;
 bool dynamic=false;
 // Deploy 34: transaction:items=... is also read without the fixed buffer (bounded at 1 MiB here).
 try{
  for(;ch!=EOF&&!isspace((unsigned char)ch);ch=_fgetc_nolock(request)){
   if(ch==0||(!dynamic&&op.size()+1>=Capacity)||op.size()>=bridge_ceiling::kWireBytes){overflow=true;return 2;}
   op.push_back((char)ch);
   if(!dynamic&&ch==':')dynamic=bridgeDynamicWirePrefix(op);   // the op name ends at its first colon
  }
  while(ch!=EOF){if(!isspace((unsigned char)ch)){overflow=true;break;}ch=_fgetc_nolock(request);}
  if(ferror(request))error="operation_file_read_failed_no_execution";
 }catch(const std::bad_alloc&){error="operation_allocation_failed_no_execution";}
 catch(const std::length_error&){error="operation_size_unrepresentable_no_execution";}
 return 2;
}
