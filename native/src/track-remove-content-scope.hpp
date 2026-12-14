#pragma once
#include "track-removal-closure.hpp"
namespace track_remove {
struct ExpressionRow{uintptr_t part=0,data=0;std::shared_ptr<note_expression_census::Frame>frame;};
using Expressions=std::vector<ExpressionRow>;
static bool has(const std::vector<uintptr_t>&ids,uintptr_t id){return std::find(ids.begin(),ids.end(),id)!=ids.end();}
static bool removalSet(const track_folder::Snapshot&s,const std::vector<uintptr_t>&tracks,bool include,std::vector<uintptr_t>&all){
 bool folder=false;for(auto&n:s.tree.nodes)if(has(tracks,n.id)&&n.type.verified&&!strcmp(n.type.type->kind,"native_folder_track"))folder=true;
 if(!folder){std::vector<track_remove_core::Node>rows;for(auto&n:s.tree.nodes)rows.push_back({n.id,n.parent,n.track,n.type.verified&&!strcmp(n.type.type->kind,"native_midi_track_event"),n.selection.known&&n.selection.selected,n.type.verified&&!n.track&&!strcmp(n.type.type->kind,"midi_part")});return track_remove_core::selectedMidiParts(rows,tracks,include,all);}
 if(!include||s.tree.nodes.empty())return false;using K=track_removal_closure::Kind;std::vector<track_removal_closure::Node>rows;
 for(auto&n:s.tree.nodes){K k=n.parent==0?K::Root:K::Unsupported;if(n.type.verified){auto kind=n.type.type->kind;if(n.track&&!strcmp(kind,"native_folder_track"))k=K::Folder;else if(n.track&&!strcmp(kind,"native_midi_track_event"))k=K::Midi;else if(!n.track&&!strcmp(kind,"midi_part"))k=K::Part;}rows.push_back({n.id,n.parent,k});}
 for(auto id:tracks){unsigned count=0;for(auto&n:s.tree.nodes)if(n.id==id){++count;if(!n.track||n.parent!=s.tree.nodes.front().id||!n.selection.known||!n.selection.selected)return false;}if(count!=1)return false;}
 std::string error;if(!track_removal_closure::closure(rows,tracks,all,error))return false;
 for(auto&n:s.tree.nodes)if(n.track&&(!n.selection.known||(n.selection.selected&&!has(all,n.id))))return false;
 // No implicit deletion through unknown or external Folder forwarding links.
 for(auto&r:s.associated){if(has(all,r.folder)){if(r.target&&!r.ownedSidecar&&(!r.targetTrack||!has(all,r.targetTrack)||r.targetGeneric!=r.targetTrack||!r.type||strcmp(r.type->kind,"native_midi_track_event")||!r.writable))return false;}else if(r.target&&(has(all,r.targetTrack)||has(all,r.targetGeneric)))return false;}
 return true;
}
static std::vector<uintptr_t>partsRemoved(const track_folder::Snapshot&s,const std::vector<uintptr_t>&tracks){std::vector<uintptr_t>all,parts;if(!removalSet(s,tracks,true,all))return parts;for(auto&n:s.tree.nodes)if(has(all,n.id)&&!n.track&&n.type.verified&&!strcmp(n.type.type->kind,"midi_part"))parts.push_back(n.id);return parts;}
static bool associatedSurvivors(const track_folder::Snapshot&a,const track_folder::Snapshot&b,const std::vector<uintptr_t>&removed){auto rows=a.associated;rows.erase(std::remove_if(rows.begin(),rows.end(),[&](const track_folder_associated::Row&r){return has(removed,r.folder);}),rows.end());return track_folder_associated::same(rows,b.associated,false)&&track_folder_associated::sidecarFlagsSame(rows,b.associated);}

static void emitSidecarScope(FILE*f,const track_folder::Snapshot&s,const std::vector<uintptr_t>&tracks){std::vector<uintptr_t>all;removalSet(s,tracks,true,all);fputc('[',f);bool comma=false;for(auto&r:s.associated)if(has(all,r.folder)&&r.ownedSidecar){if(comma)fputc(',',f);comma=true;fprintf(f,"{\"Folder_ref\":\"%llx\",\"sidecar_primary\":\"%llx\",\"sidecar_generic\":\"%llx\",\"empty_source_verified_base_MTrackEvent\":%s,\"empty_source_verified_FolderDataTrack\":%s,\"nonempty_source_verified_FolderDataTrack\":%s,\"derived_summary_count\":%u,\"lifecycle_scope\":\"Folder_association_not_tree_event_or_Part\",\"native_tree_visited_contribution\":0}",(unsigned long long)r.folder,(unsigned long long)r.target,(unsigned long long)r.targetGeneric,r.sidecar.folderData?"false":"true",r.sidecar.folderData&&r.sidecar.empty?"true":"false",r.sidecar.folderData&&!r.sidecar.empty?"true":"false",(unsigned)r.sidecar.summaries.size());}fputc(']',f);}
static bool knownRemovedContent(const track_folder::Snapshot&s,const std::vector<uintptr_t>&parts){
 for(auto id:parts){const track_folder::Music*found=nullptr;for(auto&m:s.music)if(m.part==id){if(found)return false;found=&m;}if(!found||!found->frame)return false;auto&f=found->frame->part.all;if(!f.complete||f.extraCount!=f.read.count)return false;}
 return true;
}
static bool captureExpressions(BridgeUnknown*p,uintptr_t image,const track_folder::Snapshot&s,Expressions&out){
 out.clear();auto h=(const unsigned char*)image;if(!noteExpressionCensusBinary(h)||!noteExpressionAttributesBinary(h)||!midiNoteRawLayout(h)||!midiControllerRawLayout(h)||!s.complete)return false;
 auto sources=project_part_repeat::census(p,h);if(!sources.complete||sources.parts.size()!=s.music.size())return false;
 for(auto&m:s.music){uintptr_t data=0;for(auto&source:sources.parts)if(source.id==m.part){if(data)return false;data=source.data;}if(!data)return false;MidiNoteReadArgument q;q.hasPartId=true;q.partId=m.part;MidiCensusFind find;if(!midiNoteTimeResolve(p,q,find)){releaseMidiCensusFind(find);return false;}auto first=std::make_shared<note_expression_census::Frame>(note_expression_census::capture(p,find,h));auto second=note_expression_census::capture(p,find,h);releaseMidiCensusFind(find);if(!first->complete||!second.complete||!note_expression_census::same(*first,second)||!midiUnifiedEqual(*first->part,m.frame->part.all))return false;out.push_back({m.part,data,first});}
 return true;
}
static const ExpressionRow*expression(const Expressions&s,uintptr_t part){const ExpressionRow*found=nullptr;for(auto&x:s)if(x.part==part){if(found)return nullptr;found=&x;}return found;}
static bool expressionSame(const Expressions&a,const Expressions&b){if(a.size()!=b.size())return false;for(auto&x:a){auto y=expression(b,x.part);if(!y||x.data!=y->data||!x.frame||!y->frame||!note_expression_census::same(*x.frame,*y->frame))return false;}return true;}
static bool removedExpressionSupported(const Expressions&s,const std::vector<uintptr_t>&parts){for(auto id:parts){auto x=expression(s,id);if(!x||!x->frame||!x->frame->complete)return false;}return true;}
static bool expressionSurvivors(const Expressions&a,const Expressions&b,const std::vector<uintptr_t>&removed){if(a.size()!=b.size()+removed.size())return false;for(auto&x:a)if(!has(removed,x.part)){auto y=expression(b,x.part);if(!y||x.data!=y->data||!note_expression_census::same(*x.frame,*y->frame))return false;}for(auto id:removed)if(!expression(a,id)||expression(b,id))return false;return true;}
static bool musicSurvivors(const track_folder::Snapshot&a,const track_folder::Snapshot&b,const std::vector<uintptr_t>&removed){
 if(!a.complete||!b.complete||a.music.size()!=b.music.size()+removed.size())return false;
 for(auto&m:a.music)if(!has(removed,m.part)){const track_folder::Music*next=nullptr;for(auto&n:b.music)if(n.part==m.part)next=&n;if(!next||!normalLeftFramesEqual(*m.frame,*next->frame))return false;}
 for(auto id:removed){bool old=false;for(auto&m:a.music)old|=m.part==id;if(!old)return false;for(auto&m:b.music)if(m.part==id)return false;}
 size_t mutes=0;for(auto&m:a.mutes)if(!has(removed,m.part)){++mutes;auto next=midi_note_mute::find(b.mutes,m.part,m.id);if(!next||next->muted!=m.muted)return false;}if(mutes!=b.mutes.size())return false;
 if(bool(a.audioGraph)!=bool(b.audioGraph))return false;if(a.audioGraph){auto&x=*a.audioGraph;auto&y=*b.audioGraph;if(!x.complete||!y.complete||x.audio.size()!=y.audio.size()||x.midi.size()!=y.midi.size()+removed.size())return false;for(auto&e:x.audio){auto z=audio_event_geometry::find(y,e.id);if(!z||!audio_event_geometry::audioSame(e,*z))return false;}for(auto&e:x.midi)if(!has(removed,e.id)){const audio_event_geometry::Midi*z=nullptr;for(auto&v:y.midi)if(v.id==e.id)z=&v;if(!z||!normalLeftFramesEqual(*e.frame,*z->frame))return false;}}
 return true;
}
static void emitRemovalScope(FILE*f,const track_folder::Snapshot&s,const std::vector<uintptr_t>&tracks){std::vector<uintptr_t>all;if(!removalSet(s,tracks,true,all))all=tracks;fputc('[',f);bool comma=false;for(auto&n:s.tree.nodes)if(has(all,n.id)){if(comma)fputc(',',f);comma=true;fprintf(f,"{\"event_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"kind\":",(unsigned long long)n.id,(unsigned long long)n.parent);jsonString(f,n.type.verified?n.type.type->kind:"unverified");fputc('}',f);}fputc(']',f);}
static void emitPartScope(FILE*f,const track_folder::Snapshot&s,const std::vector<uintptr_t>&tracks){auto ids=partsRemoved(s,tracks);fputc('[',f);for(size_t i=0;i<ids.size();++i){const track_folder::Music*m=nullptr;for(auto&x:s.music)if(x.part==ids[i])m=&x;fprintf(f,"%s{\"part_ref\":\"%llx\",\"all_stored_child_count\":%d,\"includes_outside_playback_bounds\":true}",i?",":"",(unsigned long long)ids[i],m?m->frame->part.all.read.count:-1);}fputc(']',f);}
}
