#pragma once
namespace audio_track_mixer_join {
struct Channel {uintptr_t canonical=0,node=0;std::string kind;};
struct Result {bool exact=false,audio=false;unsigned matches=0;uintptr_t channel=0;std::string kind;const char*error="owned_channel_not_in_current_Mixer";};
inline Result join(uintptr_t owned,const std::vector<Channel>&rows){Result r;if(!owned){r.error="owned_channel_identity_unavailable";return r;}for(auto&row:rows)if(row.canonical==owned){++r.matches;r.channel=row.node;r.kind=row.kind;}if(r.matches!=1){r.error=r.matches?"owned_channel_has_multiple_current_Mixer_matches":"owned_channel_not_in_current_Mixer";return r;}if(!r.channel||r.kind.empty()){r.error="current_Mixer_channel_role_unavailable";return r;}r.exact=true;r.audio=r.kind=="AudioChannel";r.error=nullptr;return r;}
}
