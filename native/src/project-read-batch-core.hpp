#pragma once
#include <string>
#include <vector>
namespace project_read_batch {
static const size_t maxCount=16,maxDecoded=3900,maxReply=524288;
static bool allowed(const std::string&s){
 if(s.empty()||s.size()>1024)return false;for(unsigned char c:s)if(c<32||c>126)return false;
 const char*exact[]={"inspect_mixer_channel_state","inspect_mixer_controls_state","inspect_mixer_automation_lane_candidates","inspect_native_project_activation_gate","inspect_time_grid","transport_status"};for(auto*p:exact)if(s==p)return true;
 const char*prefix[]={"inspect_project_track_tree:","inspect_project_track_row_selection:","inspect_project_repeat_parts:","inspect_midi_part_endpoint_frames:","inspect_midi_native_coordinate:","inspect_project_native_coordinates:","inspect_midi_time_canonicalization:","inspect_midi_family_context_snapshot:","inspect_note_mute:","inspect_native_note_expression_census:","inspect_midi_notes:","inspect_midi_event_families:","inspect_midi_event_channels:","inspect_cc_curve_shape:","inspect_audio_event_geometry:","inspect_midi_track_routing:","inspect_mixer_routing_destinations:"};for(auto*p:prefix)if(s.compare(0,strlen(p),p)==0)return true;return false;
}
static int hex(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;}
static bool decode(const char*s,std::vector<std::string>&rows){rows.clear();if(!s||!*s)return false;size_t total=0;std::string row;while(*s){if(*s==','){if(!allowed(row)||rows.size()>=maxCount)return false;rows.push_back(row);row.clear();++s;if(!*s)return false;continue;}int a=hex(*s++);if(a<0||!*s)return false;int b=hex(*s++);if(b<0)return false;char c=char(a*16+b);if(c<32||c>126||++total>maxDecoded)return false;row+=c;}if(!allowed(row)||rows.size()>=maxCount)return false;rows.push_back(row);return true;}
}
