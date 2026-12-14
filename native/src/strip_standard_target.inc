#pragma once
// Include after controller_readonly.inc, plugin_surface.inc and plugin slot project/channel helpers.
struct StripStandardSelector{unsigned long long epoch=0;unsigned serial=0;int slot=-1,child=-1;};
struct StripStandardTarget{BridgeUnknown*project=nullptr,*nodeIdentity=nullptr,*controller=nullptr,*controllerIdentity=nullptr,*handler=nullptr;void*channel=nullptr,*node=nullptr;Result controllerQI=-1,accessQI=-1,handlerQI=-1;const char*controllerSource="unavailable";
 uintptr_t instrumentTrack=0,instrumentPrimary=0,receiverChannel=0;
};
static void stripStandardRelease(StripStandardTarget&r){if(r.handler)r.handler->release();if(r.controllerIdentity)r.controllerIdentity->release();if(r.controller)r.controller->release();if(r.nodeIdentity)r.nodeIdentity->release();if(r.project)r.project->release();r=StripStandardTarget{};}
static bool stripStandardNode(void*channels,const StripStandardSelector&s,void**channel,void**node,const char**error){
 auto fail=[&](const char*e){if(error)*error=e;return false;};*channel=*node=nullptr;
 if(!controlEpoch||s.epoch!=controlEpoch)return fail("stale_session_epoch");if(!s.serial||s.slot<0||s.slot>5||s.child<0||s.child>7)return fail("explicit_strip_slot_child_required");
 void*ch=pluginResolveChannel(channels,s.serial);if(!ch)return fail("strip_channel_unavailable");using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
 int n=slot<Count>(ch,10)(ch);if(n<0||n>512)return fail("channel_child_count_invalid");void*group=nullptr;int matches=0;
 for(int i=0;i<n;++i){void*p=slot<Child>(ch,11)(ch,i);const char*name=p?slot<Name>(p,3)(p):nullptr;if(name&&!strcmp(name,"Strips")){group=p;++matches;}}
 if(matches!=1)return fail("strip_group_missing_or_ambiguous");int count=slot<Count>(group,10)(group);if(count<0||count>256||s.slot>=count)return fail("strip_slot_out_of_bounds");void*module=slot<Child>(group,11)(group,s.slot);if(!module)return fail("strip_slot_unavailable");count=slot<Count>(module,10)(module);if(count<0||count>512||s.child>=count)return fail("strip_loaded_child_unavailable");void*target=slot<Child>(module,11)(module,s.child);if(!target)return fail("strip_loaded_child_unavailable");*channel=ch;*node=target;if(error)*error=nullptr;return true;
}
static bool stripStandardAcquire(void*channels,const StripStandardSelector&s,StripStandardTarget&r,bool wantHandler,const char**error){
 r=StripStandardTarget{};auto fail=[&](const char*e){stripStandardRelease(r);if(error)*error=e;return false;};
 r.project=pluginCurrentProjectIdentity();if(!r.project)return fail("no_current_project_identity");if(!stripStandardNode(channels,s,&r.channel,&r.node,error)){stripStandardRelease(r);return false;}
 r.nodeIdentity=pluginStandardIdentity((BridgeUnknown*)r.node);if(!r.nodeIdentity)return fail("strip_instance_identity_unavailable");r.controller=acquiredPluginController((BridgeUnknown*)r.node,&r.controllerQI,&r.accessQI,&r.controllerSource);if(!r.controller)return fail("strip_controller_unavailable");r.controllerIdentity=pluginStandardIdentity(r.controller);if(!r.controllerIdentity)return fail("strip_controller_identity_unavailable");
 if(wantHandler){r.handlerQI=((BridgeUnknown*)r.node)->query(componentHandlerIID,(void**)&r.handler);if(r.handlerQI!=OK||!r.handler){if(r.handler){r.handler->release();r.handler=nullptr;}return fail("strip_component_handler_unavailable");}if(!pluginHandlerAbiMatches(r.handler))return fail("strip_component_handler_abi_unavailable");}
 if(error)*error=nullptr;return true;
}
static bool stripStandardSame(void*channels,const StripStandardSelector&s,const StripStandardTarget&old){
 if(!pluginSameProject(old.project))return false;StripStandardTarget fresh;const char*error=nullptr;if(!stripStandardAcquire(channels,s,fresh,false,&error))return false;bool same=fresh.project==old.project&&fresh.channel==old.channel&&fresh.nodeIdentity==old.nodeIdentity&&fresh.controllerIdentity==old.controllerIdentity;stripStandardRelease(fresh);return same;
}
static int stripStandardPolicy(const ControllerParameterInfo&info){
 if(info.flags&16)return 2; // hidden takes precedence even when SDK read-only is also set
 if(info.flags&2)return 1; // SDK hidden; not externally writable
 if(info.flags&(1<<15))return 3; // program selector; separate state transaction required
 if(!(info.flags&1)&&!(info.flags&(1<<16)))return 4; // flags0/toggle is not momentary proof
 return 0; // persistent automation/bypass candidate; host acceptance still pending
}
static const char*stripStandardPolicyName(int p){return p==1?"read_only":p==2?"hidden":p==3?"program_change":p==4?"unassessed_action_or_persistent":"persistent_parameter_candidate";}
