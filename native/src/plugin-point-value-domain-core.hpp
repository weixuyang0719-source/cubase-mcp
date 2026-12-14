#pragma once
#include "bridge-collection-ceiling.hpp"   // build 52 (d50 item 6): point count up to the request ceiling (was 32)
#include <cstdint>
#include <cmath>
#include <vector>
#include <string>
#include <unordered_set>
// Explicit type adapter; never passes normalized values through ApxSpec.linearGain.
// Build 53 (stepped parameters): a value may also be given as a step index or an option (display) name; the backend
// resolves both to the step's SDK normalized k/N against the measured codec and the plug-in's own display strings.
struct PpxSpec {int action=0;uintptr_t id=0;double time=0,normalized=0;int stepIndex=-1;std::string option;};
enum PpxValueUnit {PpxNormalized=0,PpxStepIndex=1,PpxOptionText=2};
struct PpxRequest {uint32_t expectedPid=0;uintptr_t expectedRoot=0,expectedLane=0,expectedDescriptor=0;uint64_t expectedFrame=0;std::vector<PpxSpec>edits;int valueUnit=PpxNormalized;};
static const char*ppxValueUnitName(int u){return u==PpxStepIndex?"step_index":u==PpxOptionText?"option_text":"SDK_normalized";}
static const char*ppxValidate(const PpxRequest&r){if(!r.expectedPid||!r.expectedRoot||!r.expectedLane||!r.expectedDescriptor||!r.expectedFrame)return "plugin_points_explicit_fresh_scope_and_before_frame_required";if(r.edits.empty()||r.edits.size()>size_t(bridge_ceiling::kRequestItems))return "plugin_point_edit_count_1_to_request_ceiling_required_no_implicit_chunk";std::unordered_set<uintptr_t>seen;seen.reserve(r.edits.size()*2);/* 52.1: hashed duplicate check */for(size_t i=0;i<r.edits.size();++i){auto&e=r.edits[i];if(e.action<1||e.action>5)return "plugin_point_action_invalid";if((e.action==1)!=(e.id==0))return "plugin_point_add_zero_id_others_exact_existing_id_required";if((e.action==1||e.action==3||e.action==4)&&(!std::isfinite(e.time)||e.time<0||e.time>1000000))return "plugin_point_explicit_project_seconds_invalid";if((e.action==1||e.action==2||e.action==4)&&(!std::isfinite(e.normalized)||e.normalized<0||e.normalized>1))return "plugin_point_SDK_normalized_0_1_required";if((e.action==2||e.action==5)&&e.time!=0)return "plugin_point_unused_time_must_be_zero";if((e.action==3||e.action==5)&&e.normalized!=0)return "plugin_point_unused_normalized_must_be_zero";if(e.action!=1&&!seen.insert(e.id).second)return "plugin_duplicate_existing_point_id";}return nullptr;}
// Raw native frame CAS token, not a unit conversion. Session identities and all
// ordered point time/value/flags/property/shape fields are included explicitly.
static uint64_t ppxFrameToken(const ApxFrame&f,uintptr_t descriptor){if(!f.complete||!descriptor)return 0;uint64_t hash=1469598103934665603ull;auto add=[&](const void*p,size_t n){auto b=(const unsigned char*)p;while(n--){hash^=*b++;hash*=1099511628211ull;}};auto u=[&](uint64_t x){add(&x,sizeof(x));};u(f.project);u(f.owner);u(f.collection);u(f.lane);u(descriptor);u(uint32_t(f.nativeKey));u(f.rows.size());for(auto&r:f.rows){u(r.id);add(&r.time,sizeof(r.time));add(&r.value,sizeof(r.value));u(r.flags);u(r.propertyStore);u(r.shape);u(r.shapeVT);u(r.interpolatorVT);add(r.xyw,sizeof(r.xyw));}return hash?hash:1;}
