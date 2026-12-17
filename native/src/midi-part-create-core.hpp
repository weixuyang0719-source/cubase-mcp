#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include "midi-content-core.hpp"
namespace midi_part_create_core {
struct Geometry {bool available=false;double start=0,end=0,nativeStart=0,nativeEnd=0,localStart=0,length=0,origin=0;const char*error="parent_endpoint_mapping_unavailable";};
template<class Query> Geometry geometry(double start,double end,Query query){Geometry g;if(!std::isfinite(start)||!std::isfinite(end)||start<0||!(start<end)){g.error="finite_nonnegative_ordered_canonical_endpoints_required";return g;}auto a=query(start),b=query(end);if(!a.available||!b.available||a.secondNative!=a.native||b.secondNative!=b.native||a.contextOriginNative!=b.contextOriginNative)return g;g.start=a.seconds;g.end=b.seconds;g.nativeStart=a.native;g.nativeEnd=b.native;g.localStart=a.contextLocalNative;g.origin=a.contextOriginNative;g.length=b.native-a.native;if(!std::isfinite(g.start)||!std::isfinite(g.end)||!(g.start<g.end)||!std::isfinite(g.length)||g.length<=0||g.localStart+g.origin!=g.nativeStart){g.error="mapped_endpoint_order_or_parent_origin_unverified";return g;}g.available=true;g.error=nullptr;return g;}
template<class Rows> bool singleInsertionPaths(const Rows&before,const Rows&after,uintptr_t created){using Node=typename Rows::value_type;const Node*added=nullptr;for(auto&n:after)if(n.id==created){if(added)return false;added=&n;}if(!added||added->path.empty()||after.size()!=before.size()+1)return false;size_t j=0,depth=added->path.size()-1;for(auto&n:after){if(n.id==created)continue;if(j>=before.size())return false;auto&old=before[j++];if(n.id!=old.id||n.parent!=old.parent)return false;auto expected=old.path;bool sibling=expected.size()>depth;for(size_t i=0;sibling&&i<depth;++i)if(expected[i]!=added->path[i])sibling=false;if(sibling&&expected[depth]>=added->path[depth])++expected[depth];if(n.path!=expected)return false;}return j==before.size();}
inline bool pendingAllows(const char*op){if(!op)return false;if(!strncmp(op,"edit_midi_part_content:",23)){MidiContentRequest request;return parseMidiContentRequest(op+23,request)&&request.action==MidiContentAction::InspectMute;}const char*end=strchr(op,':');size_t length=end?(size_t)(end-op):strlen(op);
// A PENDING PART-CREATE RECEIPT MUST NOT BLOCK READS.
// The old rule was a hand-written list of names, and everything outside it was refused, so an agent that
// was merely trying to LOOK was told it was trying to WRITE, and it went off to find another write path
// instead of resolving the receipt. Reads neither create nor consume a receipt, so they cannot worsen the
// pending state.
// SCALE, MEASURED against the tool registry (620 tools, 294 read-only): 215 operation names match the four
// prefixes below -- inspect_ 200, list_ 5, query_ 6, convert_ 4. Exactly one of those 215 is not a read.
// An earlier version of this comment said the old rule "refused 174 READ-shaped operations"; that figure
// could not be reproduced from this tree and has been withdrawn rather than repeated.
// THE ONE EXCEPTION IS NAMED, NOT PREFIXED AWAY. `inspect_selection_range` matches every prefix and is
// still not a read: it moves the playhead and cannot restore it. A prefix test alone would open that hole,
// so it is excluded explicitly, before any prefix test runs.
auto starts=[&](const char*p,size_t n){return length>=n&&! compat_pins::compare(op,p,n);};
auto equals=[&](const char*p){return length==strlen(p)&&! compat_pins::compare(op,p,length);};
if(equals("inspect_selection_range"))return false;
if(starts("inspect_",8)||starts("list_",5)||starts("query_",6)||starts("convert_",8))return true;
// Preserve the existing emergency Stop exception for the scoped equivalent.
    // Parse the PID/root again in setTransportPlayback. Never admit Play,
    // automatic resume, a movement or the phrase capability through this path.
    constexpr char scopedStop[]="set_transport_playback:stop:expected_pid=";
    if(!strncmp(op,scopedStop,sizeof(scopedStop)-1))return true;
const char*always[]={"status","transport_status","transport_stop","control_created_midi_part","recover_native_project_receipt_owner","release_editor_event_selection"};
for(auto name:always)if(equals(name))return true;
const char*reads[]={"inspect_native_project_activation_gate","inspect_native_project_receipt_owners","inspect_native_project_activation","inspect_host_dialogs","inspect_project_arrange_owned_views","inspect_project_track_tree","inspect_project_track_row_selection","inspect_project_repeat_parts","inspect_midi_notes","inspect_midi_event_families","inspect_midi_event_channels","inspect_event_times","inspect_channel_owned_automation","inspect_audio_event_geometry","inspect_part_event_selection","inspect_project_part_selection","inspect_midi_family_context_snapshot","inspect_midi_part_endpoint_frames","inspect_cc_curve_shape","inspect_mixer_channel_state","inspect_mixer_controls_state","inspect_midi_track_routing","inspect_project_history","inspect_project_history_command_tree","inspect_created_midi_part_receipt"};for(auto name:reads)if(equals(name))return true;return false;}
// Retain only releases this receipt; current-root/reference qualification is in
// the caller. History/snapshot equality protects Undo, never metadata acceptance.
struct Eligibility{bool undo=false,retain=false;};
inline Eligibility eligibility(bool applied,bool unknown,bool sealedAfter,bool owner,bool history,bool freshAfter,bool effectVerified){bool undo=applied&&!unknown&&sealedAfter&&owner&&history&&freshAfter;return {undo,applied&&!unknown&&effectVerified};}
inline bool overlap(double a,double b,double s,double e){return a<e&&s<b;}
inline bool detachedExact(const Geometry&g,double storedStart,double storedLength,double canonicalStart,double canonicalLength,double convertedLength,bool empty){return g.available&&empty&&storedStart==g.localStart&&storedLength==g.length&&canonicalStart==g.start&&canonicalLength==g.end-g.start&&convertedLength==g.length;}
}
