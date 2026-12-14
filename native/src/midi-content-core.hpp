#pragma once
#include <stdint.h>
#include <cstring>
#include <cstdio>
#include <string>
enum class MidiContentAction{Draw,Erase,TrimNotes,TransformNotes,ProcessVelocity,ProcessRelease,ProcessCCValues,InspectMute,MuteNotes,ResizeLeft,ResizeRight};
struct MidiContentRequest{uint32_t pid=0;uintptr_t root=0;MidiContentAction action{};std::string actionName,body;};
static bool parseMidiContentRequest(const char*arg,MidiContentRequest&r){
 r={};if(!arg||strlen(arg)+strlen("edit_midi_part_content:")>8191||strpbrk(arg," \t\r\n"))return false;unsigned pid=0;unsigned long long root=0;char action[32]{};int n=0;
 if(sscanf(arg,"expected_pid=%u:expected_root=%llx:action=%31[^:]:%n",&pid,&root,action,&n)!=3||!n||!pid||!root||!arg[n])return false;
 char prefix[140]{};snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:action=%s:",pid,root,action);if((size_t)n!=strlen(prefix)|| compat_pins::compare(prefix,arg,n))return false;
 r.pid=pid;r.root=(uintptr_t)root;r.actionName=action;r.body=arg+n;
 if(r.actionName=="draw")r.action=MidiContentAction::Draw;else if(r.actionName=="erase")r.action=MidiContentAction::Erase;else if(r.actionName=="trim_note_lengths")r.action=MidiContentAction::TrimNotes;else if(r.actionName=="transform_notes")r.action=MidiContentAction::TransformNotes;else if(r.actionName=="process_note_velocity")r.action=MidiContentAction::ProcessVelocity;else if(r.actionName=="process_note_release_velocity")r.action=MidiContentAction::ProcessRelease;else if(r.actionName=="process_cc_values")r.action=MidiContentAction::ProcessCCValues;else if(r.actionName=="inspect_note_mute")r.action=MidiContentAction::InspectMute;else if(r.actionName=="mute_notes")r.action=MidiContentAction::MuteNotes;else if(r.actionName=="resize_part_left")r.action=MidiContentAction::ResizeLeft;else if(r.actionName=="resize_part_right")r.action=MidiContentAction::ResizeRight;else return false;return true;
}
// Shared sequencing: parse/PID before any project access; every guard before one delegate.
template<class Ops>static const char* runMidiContentRequest(unsigned long long id,const char*arg,Ops&ops){
 MidiContentRequest request;if(!parseMidiContentRequest(arg,request))return "explicit_canonical_PID_root_action_and_part_payload_required";
 if(request.pid!=ops.pid())return "expected_pid_mismatch_no_project_access";
 const char*error=ops.parsePayload(request);if(error)return error;
 if((error=ops.open(request)))return error;
 if((error=ops.validateTargets(request)))return error;
 if((error=ops.precommit(request)))return error;
 ops.dispatch(id,request);return nullptr;
}
