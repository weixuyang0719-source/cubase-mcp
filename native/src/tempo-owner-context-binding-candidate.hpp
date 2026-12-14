#pragma once
// Reuses production generic iterator and context-child accessors. No tempo edit/unknown node method.
struct TempoOwnerContextBinding {BridgeUnknown*generic=nullptr;BridgeUnknown*context=nullptr;int walked=0,matches=0;bool truncated=false,cycle=false,queryFailed=false;uintptr_t observedContext=0,observedContextVtable=0,observedContextPrimary=0,observedContextOwner=0;const char*contextError=nullptr;const char*error="tempo_owner_not_in_project_tree";};
static void releaseTempoOwnerBinding(TempoOwnerContextBinding&r){if(r.generic)r.generic->release();if(r.context)r.context->release();r.generic=r.context=nullptr;}
static void walkFreshTempoOwnerBinding(BridgeUnknown*event,BridgeUnknown*context,uintptr_t expectedOwner,const unsigned char*h,int depth,BridgeUnknown**ancestors,TempoOwnerContextBinding&r){
 if(!event)return;if(depth>=midiPartResolveMaxDepth||r.walked>=midiPartResolveMaxWalk){r.truncated=true;return;}for(int i=0;i<depth;++i)if(ancestors[i]==event){r.cycle=true;return;}ancestors[depth]=event;++r.walked;
 void*vt=nullptr;if((uintptr_t)event==expectedOwner+0x20&&nativePointerAt(event,0,&vt)&&vt==h+0x61dd068){++r.matches;r.observedContext=(uintptr_t)context;void*contextVt=nullptr;nativePointerAt(context,0,&contextVt);r.observedContextVtable=(uintptr_t)contextVt;auto cp=probeMidiTimeContext(context,h);r.observedContextPrimary=cp.primary_id;r.observedContextOwner=cp.owner_id;r.contextError=cp.error;if(cp.error||cp.owner_id!=expectedOwner){r.error="tempo_tree_context_owner_mismatch";return;}if(r.matches==1){r.generic=event;event->addRef();r.context=context;context->addRef();r.error=nullptr;}return;}
 if(midiPartConcreteRole(event,h))return;
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);using Context=BridgeUnknown*(*)(void*,void*);
 auto it=slot<Iterator>(event,28)(event);if(!it)return;bool ended=false;
 for(size_t n=0;n<bridge_ceiling::kChildrenPerNode&&r.walked<midiPartResolveMaxWalk;++n){if(slot<End>(it,4)(it)){ended=true;break;}auto child=slot<Next>(it,3)(it);if(!child){r.queryFailed=true;r.error="tempo_tree_child_query_failed";break;}BridgeUnknown*g=nullptr;if(child->query(genericEventID,reinterpret_cast<void**>(&g))==OK&&g){auto c=context?slot<Context>(context,3)(context,child):nullptr;walkFreshTempoOwnerBinding(g,c,expectedOwner,h,depth+1,ancestors,r);if(c)c->release();g->release();}else{if(g)g->release();r.queryFailed=true;r.error="tempo_generic_qi_failed";}}
 if(!ended)r.truncated=true;it->release();
}
static TempoOwnerContextBinding acquireFreshTempoOwnerContext(BridgeUnknown*project,uintptr_t expectedOwner,const unsigned char*h){
 TempoOwnerContextBinding r;void*vt=nullptr;if(!project||!expectedOwner||!nativePointerAt((void*)expectedOwner,0,&vt)||vt!=h+0x61dcb80){r.error="verified_tempo_owner_primary_required";return r;}
 BridgeUnknown*root=nullptr;if(project->query(genericEventID,reinterpret_cast<void**>(&root))!=OK||!root){if(root)root->release();r.error="project_generic_qi_failed";return r;}
 using Context=BridgeUnknown*(*)(void*,void*);auto context=slot<Context>(project,16)(project,nullptr);BridgeUnknown*ancestors[midiPartResolveMaxDepth+1]={};walkFreshTempoOwnerBinding(root,context,expectedOwner,h,0,ancestors,r);if(context)context->release();root->release();
 if(r.truncated||r.cycle||r.queryFailed||r.matches!=1||!r.generic||!r.context){releaseTempoOwnerBinding(r);if(r.truncated)r.error="tempo_tree_incomplete";else if(r.cycle)r.error="tempo_tree_cycle";else if(r.queryFailed)r.error="tempo_tree_query_failed";else if(r.matches!=1)r.error="tempo_owner_unique_match_required";}return r;
}


