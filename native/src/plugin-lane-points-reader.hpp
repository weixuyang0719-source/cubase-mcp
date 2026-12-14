#pragma once
#include "bridge-edit-ambient.hpp"
// Uses the existing float-point and CC-shape reader. No value conversion,
// lookup(create=true), editor preparation, or timeline mutation is performed.
static void pluginLaneEmitStoredPointFrame(FILE*f,BridgeUnknown*project,BridgeUnknown*lane,bool association){
 ApxFrame frame;frame.project=(uintptr_t)project;frame.lane=(uintptr_t)lane;
 const char*error=association?nullptr:"qualified_plugin_lane_required";
 auto base=(uintptr_t)GetModuleHandleW(nullptr);
 BridgeUnknown*root=nullptr,*context=nullptr,*iterator=nullptr;
 const char*why=nullptr;auto history=association?checkedProjectHistory(project,&why):nullptr;
 auto top=history?bridge_edit::top<void*(*)(void*)>(history):nullptr;
 if(!error&&(!history||!apxPointNativeBinary((const unsigned char*)base)))error="point_profile_or_history_unavailable";
 if(!error){using Get=BridgeUnknown*(*)(void*,void*);root=slot<Get>(project,16)(project,nullptr);if(root)context=slot<Get>(root,3)(root,lane);if(!context)error="lane_time_context_unavailable";}
 if(!error){iterator=slot<BridgeUnknown*(*)(void*)>(lane,28)(lane);if(!iterator)error="point_iterator_unobserved";}
 if(!error){apxCollectPointRows(iterator,context,base,frame.rows,nullptr,[](const ApxRow&){return true;},&error);iterator=nullptr;}
 auto current=currentProjectOwned();bool same=current==project;if(current)current->release();
 bool preserved=same&&history&&checkedProjectHistory(project,&why)==history&&bridge_edit::top<void*(*)(void*)>(history)==top;
 if(!error&&!preserved)error="project_or_history_changed_during_point_read";
 frame.complete=!error;
 fprintf(f,",\"stored_points_read\":%s,\"stored_point_frame\":{\"complete\":%s,\"read_only\":true,\"project_history_unchanged\":%s,\"time_unit\":\"lane_context_scalar_unqualified\",\"value_unit\":\"native_float_unqualified\",\"SDK_normalized_equivalence_verified\":false,\"observed_count\":%zu,\"points\":",frame.complete?"true":"false",frame.complete?"true":"false",preserved?"true":"false",frame.rows.size());
 apxEmitRows(f,frame,nullptr);fputs(",\"error\":",f);jsonString(f,error);fputc('}',f);
 if(iterator)iterator->release();if(context)context->release();if(root)root->release();
}
