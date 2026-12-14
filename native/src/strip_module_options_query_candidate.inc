#pragma once
#include <memory>
#include "strip_effecttype_cached_options_candidate.hpp"
#include "strip_menu_typed_cid.inc"
#ifndef STRIP_MENU_PREPARE
#define STRIP_MENU_PREPARE(binding) slot<void(*)(void*)>((void*)binding,70)((void*)binding)
#endif
struct StripMenuOwnerRow{BridgeUnknown*identity=nullptr,*controllerIdentity=nullptr;int slot=-1,child=-1;std::unique_ptr<StripStandardSnapshot>values;};
struct StripMenuOwnerState{BridgeUnknown*project=nullptr;void*channel=nullptr;std::vector<StripMenuOwnerRow>rows;bool complete=false;};
static void releaseStripMenuOwner(StripMenuOwnerState&s){for(auto&r:s.rows){if(r.controllerIdentity)r.controllerIdentity->release();if(r.identity)r.identity->release();}s.rows.clear();if(s.project)s.project->release();s.project=nullptr;s.complete=false;}
static bool captureStripMenuOwner(void*channels,const StripStandardSelector&selector,StripMenuOwnerState&out,const char**error){releaseStripMenuOwner(out);auto fail=[&](const char*e){releaseStripMenuOwner(out);if(error)*error=e;return false;};out.project=pluginCurrentProjectIdentity();if(!out.project)return fail("no_current_project_identity");void*module=nullptr;if(!stripModuleParent(channels,selector,&out.channel,&module,error)){releaseStripMenuOwner(out);return false;}
 using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);void*group=nullptr;int count=slot<Count>(out.channel,10)(out.channel);for(int i=0;i<count;++i){void*g=slot<Child>(out.channel,11)(out.channel,i);const char*n=g?slot<Name>(g,3)(g):nullptr;if(n&&!strcmp(n,"Strips"))group=g;}if(!group)return fail("strip_group_unavailable");count=slot<Count>(group,10)(group);if(count<0||count>6)return fail("strip_module_scope_count_invalid");out.rows.reserve(54);
 for(int k=0;k<count;++k){void*m=slot<Child>(group,11)(group,k);if(!m)return fail("strip_module_scope_unavailable");int children=slot<Count>(m,10)(m);if(children<0||children>8)return fail("strip_module_children_count_invalid");for(int j=-1;j<children;++j){void*node=j<0?m:slot<Child>(m,11)(m,j);if(!node)return fail("strip_module_child_unavailable");StripMenuOwnerRow r;r.slot=k;r.child=j;r.identity=pluginStandardIdentity((BridgeUnknown*)node);if(!r.identity)return fail("strip_module_identity_unavailable");if(j>=0){Result qr=-1,ar=-1;const char*source=nullptr;BridgeUnknown*c=acquiredPluginController((BridgeUnknown*)node,&qr,&ar,&source);if(c){r.controllerIdentity=pluginStandardIdentity(c);r.values=std::make_unique<StripStandardSnapshot>();const char*e=nullptr;if(!r.controllerIdentity||!stripStandardSnapshot(c,*r.values,&e)){c->release();if(r.controllerIdentity)r.controllerIdentity->release();r.identity->release();return fail(e?e:"strip_controller_identity_unavailable");}c->release();}}out.rows.push_back(std::move(r));}}
 out.complete=true;if(error)*error=nullptr;return true;
}
static bool stripMenuOwnerEqual(const StripMenuOwnerState&a,const StripMenuOwnerState&b){if(!a.complete||!b.complete||a.project!=b.project||a.channel!=b.channel||a.rows.size()!=b.rows.size())return false;for(size_t i=0;i<a.rows.size();++i){auto&x=a.rows[i];auto&y=b.rows[i];if(x.slot!=y.slot||x.child!=y.child||x.identity!=y.identity||x.controllerIdentity!=y.controllerIdentity||bool(x.values)!=bool(y.values))return false;if(x.values&&!stripStandardEqual(*x.values,*y.values))return false;}return true;}
struct StripMenuQueryResult{StripCachedOptions data;std::vector<StripMenuCIDRead> optionCIDs;bool contextVerified=false,prepareAttempted=false,projectControlledStateUnchanged=false;Result currentBefore=-1,currentAfter=-1;NativePluginUID beforeCID={},afterCID={};const char*error=nullptr;};
static StripMenuQueryResult queryStripModuleOptions(void*channels,const StripStandardSelector&s,RouteRead&memory,bool prepare,bool guiThreadLease){StripMenuQueryResult out;StripMenuOwnerState before,after;BridgeUnknown*p=nullptr,*service=nullptr;auto cleanup=[&](){if(service)service->release();if(p)p->release();releaseStripMenuOwner(before);releaseStripMenuOwner(after);};
 if(!captureStripMenuOwner(channels,s,before,&out.error)){cleanup();return out;}void*channel=nullptr,*module=nullptr;if(!stripModuleParent(channels,s,&channel,&module,&out.error)){cleanup();return out;}p=STRIP_MODULE_PARAMETER(module,"effectType");if(!p||!STRIP_MODULE_SUPPORTED(p)){out.error="effect_type_parameter_unsupported";cleanup();return out;}service=STRIP_MODULE_SERVICE();if(!service){out.error="selection_service_unavailable";cleanup();return out;}out.currentBefore=STRIP_MODULE_GET(service,p,&out.beforeCID);if(out.currentBefore!=OK&&!(out.currentBefore==1&&pluginUIDZero(out.beforeCID))){out.error="current_selection_before_unverified";cleanup();return out;}
 out.data = readStripEffectTypeCachedOptions(memory, uintptr_t(p));
 const auto binding = out.data.binding, menu = out.data.menu;
 const auto current = out.data.options.currentID, role = out.data.role;
 const auto extra = out.data.extraFlag;
 if (channel != before.channel || !pluginSameProject(before.project) || !binding ||
     !out.data.roleKnown || !out.data.extraFlagKnown ||
     !isStockStripMenuSlot(memory, uintptr_t(module), uintptr_t(p), role)) {
     out.error = "strip_menu_requires_current_stock_strip_binding";
     cleanup();
     return out;
 }
 if (prepare && role != 4) {
     uintptr_t method = 0;
     if (!guiThreadLease || !out.data.options.available || out.data.options.truncated ||
         !rr(memory, memory.imageBase + plugin_selector1530::primaryVT + 70 * 8, &method, 8) ||
         method != memory.imageBase + 0x2c38d10) {
         out.error = "strip_menu_prepare_requires_GUI_owned_verified_binding";
         cleanup();
         return out;
     }
     StripMenuOwnerState precommit;
     void* currentChannel = nullptr;
     void* currentModule = nullptr;
     const bool stable = captureStripMenuOwner(channels, s, precommit, &out.error) &&
         stripMenuOwnerEqual(before, precommit) && pluginSameProject(before.project) &&
         stripModuleParent(channels, s, &currentChannel, &currentModule, &out.error) &&
         currentChannel == channel && currentModule == module &&
         isStockStripMenuSlot(memory, uintptr_t(currentModule), uintptr_t(p), role);
     releaseStripMenuOwner(precommit);
     const auto fresh = readStripEffectTypeCachedOptions(memory, uintptr_t(p));
     if (!stable || !fresh.roleKnown || !fresh.extraFlagKnown || !fresh.options.available || fresh.options.truncated ||
         fresh.binding != binding || fresh.menu != menu || fresh.role != role ||
         fresh.extraFlag != extra || fresh.options.currentID != current) {
         out.error = "strip_menu_owner_or_binding_changed_before_prepare";
         cleanup();
         return out;
     }
     out.prepareAttempted = true;
     STRIP_MENU_PREPARE(binding);
     out.data = readStripEffectTypeCachedOptions(memory, uintptr_t(p));
 }
 if(out.data.options.available&&!out.data.options.truncated){for(auto&item:out.data.options.items)out.optionCIDs.push_back(readStripMenuTypedCID(memory,out.data.options,item.idKnown?item.id:0));}
 if(out.prepareAttempted&&out.data.options.available&&out.data.options.items.empty())out.data.options.status="prepared_slot_cache_empty_no_entries_observed";
 out.currentAfter=STRIP_MODULE_GET(service,p,&out.afterCID);bool selection=out.currentAfter==out.currentBefore&&pluginUIDEqual(out.beforeCID,out.afterCID);bool bindingStable=out.data.binding==binding&&out.data.menu==menu&&out.data.roleKnown&&out.data.extraFlagKnown&&out.data.options.currentID==current&&out.data.role==role&&out.data.extraFlag==extra;
 bool captured=captureStripMenuOwner(channels,s,after,&out.error);out.projectControlledStateUnchanged=selection&&bindingStable&&captured&&stripMenuOwnerEqual(before,after);out.contextVerified=out.projectControlledStateUnchanged;if(!out.contextVerified)out.error="strip_menu_query_changed_controlled_project_state";cleanup();return out;
}
