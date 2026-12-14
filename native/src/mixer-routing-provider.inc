#pragma once
#include "bridge-edit-ambient.hpp"
#include "strip_cached_menu_reader.hpp"
#include "mixer-routing-owned-load-permit.hpp"
#include <functional>
namespace mixer_routing_provider {
// Formal project layout and canonical IUnknown are distinct interface roles.
struct ProjectRoles{
 BridgeUnknown*root=nullptr,*identity=nullptr;
 ~ProjectRoles(){if(identity)identity->release();if(root)root->release();}
 bool acquire(uintptr_t expectedRoot){root=currentProjectOwned();if(!root||(uintptr_t)root!=expectedRoot)return false;identity=pluginStandardIdentity(root);return identity&&pluginSameProject(identity);}
 bool current(){auto fresh=currentProjectOwned();bool formalSame=fresh&&fresh==root;if(fresh)fresh->release();return formalSame&&identity&&pluginSameProject(identity);}
};
static bool copy(void*,uintptr_t address,void*out,size_t size){return nativeWindowContextRead(address,out,size);}
static bool bytes(uintptr_t b,uintptr_t rva,const unsigned char*expected,size_t n){unsigned char got[128]{};return n<=sizeof(got)&&nativeWindowContextRead(b+rva,got,n)&&! compat_pins::compare(got,expected,n);}
// Closed native constructor/QI/menu-builder/layout evidence for15.0.30.
// New constructor stores the native registry+990 at binding+70 (old+940);
// callers never derive/use that registry offset themselves.
static bool closedProfile(uintptr_t b){struct Pin{uintptr_t rva;size_t size;uint64_t hash;};static const Pin pins[]={{0x3559650,226,0x4596ddf348e6bfd4ULL},{0x19ddaa0,261,0x47ebc5c03f1e4763ULL},{0x355a0e0,1719,0xb6eba748079819c0ULL},{0x46c12b0,262,0x1d08fded70eb859fULL},{0x46c2300,106,0xedc6a8d257b2f1e7ULL},{0x46c3230,168,0x9d4e8bf3995258dULL},{0x46ca670,90,0xe0ea3bcab07e95f1ULL}};for(auto&p:pins){std::vector<unsigned char>v(p.size);if(!nativeWindowContextRead(b+p.rva,v.data(),v.size()))return false;uint64_t h=14695981039346656037ULL;for(auto c:v){h^=c;h*=1099511628211ULL;}if(h!=p.hash)return false;}return true;}
static bool profile(uintptr_t b){
 if(!closedProfile(b))return false;
 static constexpr const auto& ctor = ::compat_pins::tokens.k521;
 static constexpr const auto& getter = ::compat_pins::tokens.k522;
 static constexpr const auto& adapter = ::compat_pins::tokens.k523;
 return bytes(b,0x3559660,ctor,sizeof(ctor))&&bytes(b,0x46d3540,getter,sizeof(getter))&&bytes(b,0x35599d0,adapter,sizeof(adapter));
}
static bool prepareProfile(uintptr_t b){
 if(!closedProfile(b))return false;
 static constexpr const auto& p0 = ::compat_pins::tokens.k524;
 if(!bytes(b,0x46d3710,p0,sizeof(p0)))return false;
 static constexpr const auto& p1 = ::compat_pins::tokens.k525;
 if(!bytes(b,0x35597c0,p1,sizeof(p1)))return false;
 return true;
}
struct ItemState{bool known=false,enabled=false,separator=false,selectable=false;int nativeKind=-1;};
static ItemState classifyNativeMenuItem(int kind,int flags,bool separator,bool hasSubmenu,bool idKnown){ItemState s;if(kind!=(hasSubmenu?1:separator?2:0)||flags<0||flags>3)return s;s.known=true;s.nativeKind=kind;s.separator=separator;s.enabled=(flags&1)!=0;s.selectable=s.enabled&&!separator&&!hasSubmenu&&idKnown;return s;}
static ItemState itemState(RouteRead&memory,const RouteOption&q){ItemState s;uintptr_t vt=0,svt=0,flagsFn=0,kindFn=0,separatorFn=0;auto b=memory.imageBase;
 if(!q.itemAddress||!q.flagsKnown||!q.submenuKnown||!rr(memory,q.itemAddress,&vt,8)||!rr(memory,q.itemAddress+0x10,&svt,8)||!rr(memory,svt+0x38,&flagsFn,8)||flagsFn!=b+0x46c2170||!rr(memory,svt+0x18,&kindFn,8)||kindFn!=b+0x46c20a0||!rr(memory,vt+0xd0,&separatorFn,8))return s;
 static constexpr const auto& state = ::compat_pins::tokens.k526;
 if(!bytes(b,0x46c2170,state,sizeof(state)))return s;
 static constexpr const auto& kind = ::compat_pins::tokens.k527;
 if(!bytes(b,0x46c20a0,kind,sizeof(kind)))return s;
 static constexpr const auto& defaultEnabled = ::compat_pins::tokens.k528;
 if(!bytes(b,0x46c1371,defaultEnabled,sizeof(defaultEnabled)))return s;
 if(separatorFn!=b+0x26a5490&&separatorFn!=b+0x46c23d0)return s;
 static constexpr const auto& separatorFalse = ::compat_pins::tokens.k529;
 if(!bytes(b,0x26a5490,separatorFalse,sizeof(separatorFalse)))return s;
 static constexpr const auto& separatorPredicate = ::compat_pins::tokens.k530;
 if(!bytes(b,0x46c23d0,separatorPredicate,sizeof(separatorPredicate)))return s;
 using Kind=int32_t(*)(void*);using Separator=bool(*)(void*);int k=((Kind)kindFn)((void*)(q.itemAddress+0x10));bool sep=((Separator)separatorFn)((void*)q.itemAddress);int32_t f=((Kind)flagsFn)((void*)(q.itemAddress+0x10));
 if(f!=(int32_t)(q.flags&3))return s;return classifyNativeMenuItem(k,f,sep,q.submenu!=0,q.idKnown);
}
static uint64_t treeToken(const RouteOptions&o){uint64_t h=14695981039346656037ULL;auto add=[&](uint64_t v){for(int i=0;i<8;++i){h^=(unsigned char)(v>>(i*8));h*=1099511628211ULL;}};add(o.listFlags);add(o.items.size());for(auto&q:o.items){add(q.path.size());for(auto v:q.path)add(v);add(q.idKnown);add((uint32_t)q.id);add(q.flagsKnown);add(q.flags);add(q.submenuKnown);add(q.submenu!=0);add(q.nameKnown);add(q.display.size());for(auto c:q.display)add(c);}return h;}
struct Row{
 std::string key,status;uintptr_t wrapperVT=0,binding=0,menu=0;bool available=false,role=false,provider=false,stable=false,currentKnown=false,preparationAttempted=false;
 int32_t current=0,filterRole=-1;float wrapperRaw=0;std::string display;RouteOptions options{};std::vector<ItemState>itemStates;
};
static bool same(const RouteOptions&a,const RouteOptions&b){
 if(a.available!=b.available||a.currentID!=b.currentID||a.listFlags!=b.listFlags||a.selectedMatched!=b.selectedMatched||a.truncated!=b.truncated||a.items.size()!=b.items.size())return false;
 for(size_t i=0;i<a.items.size();++i){auto&x=a.items[i];auto&y=b.items[i];if(x.path!=y.path||x.idKnown!=y.idKnown||(x.idKnown&&x.id!=y.id)||x.nameKnown!=y.nameKnown||x.display!=y.display||x.flagsKnown!=y.flagsKnown||(x.flagsKnown&&x.flags!=y.flags)||x.submenuKnown!=y.submenuKnown||x.submenu!=y.submenu)return false;}return true;
}
static Row inspect(void*channel,const char*key,RouteRead&memory,bool prepare=false,const Row*expected=nullptr,const std::function<bool()>&guard={},unsigned long long requestId=0){
 Row r;r.key=key;r.status="parameter_not_available";BridgeUnknown*p=parameterInScope(channel,key,nullptr,0,nullptr);if(!p)return r;r.available=true;
 struct Owned{BridgeUnknown*p;~Owned(){if(p)p->release();}}owned{p};
 uintptr_t b=memory.imageBase,primaryVT=0,qi=0,rawFn=0,providerVT=0,list=0;
 if(!nativeWindowContextRead((uintptr_t)p,&r.wrapperVT,8)||r.wrapperVT!=b+0x627c328){r.status="not_exact_VSTBusValue_HostParameter_role";return r;}
 r.binding=(uintptr_t)p-0x10;
 if(!nativeWindowContextRead(r.binding,&primaryVT,8)||primaryVT!=b+0x627c0e8||!nativeWindowContextRead(primaryVT,&qi,8)||qi!=b+0x19ddaa0||!nativeWindowContextRead(r.wrapperVT+0xe0,&rawFn,8)||rawFn!=b+0x35599d0||!profile(b)){r.status="VSTBusValue_profile_unverified";return r;}
 std::string kind;if(!classKey(memory,r.binding,&kind)||kind!="VSTBusValue"){r.status="VSTBusValue_class_unverified";return r;}
 r.role=true;char text[1024]{};bool whole=false;
 if(!nativeWindowContextRead(r.binding+0x40,&r.current,4)||!nativeWindowContextRead(r.binding+0xa0,&r.filterRole,4)||!nativeWindowContextRead(r.binding+0x58,&list,8)||!instrumentLoadDisplay(p,text,sizeof(text),&whole)||!whole){r.status="binding_or_display_unreadable";return r;}
 r.wrapperRaw=instrumentLoadRaw(p);r.display=text;if(!_finite(r.wrapperRaw)||r.wrapperRaw!=(float)r.current){r.status="typed_integer_and_wrapper_float_disagree";return r;}r.currentKnown=true;
 static const UID menuProviderIID={0x25,0x8b,0x28,0x26,0x39,0x9c,0xda,0x43,0x9c,0x4c,0xa1,0x2d,0xb6,0x82,0x16,0x0e};
 BridgeUnknown*pin=nullptr;Result qr=p->query(menuProviderIID,(void**)&pin);
 if(qr!=OK||!pin){r.status="formal_menu_provider_QI_unavailable";return r;}
 Owned provider{pin};uintptr_t fn=0;
 if((uintptr_t)pin!=r.binding+0x50||!nativeWindowContextRead((uintptr_t)pin,&providerVT,8)||providerVT!=b+0x627c470||!nativeWindowContextRead(providerVT+0x28,&fn,8)||fn!=b+0x46d3540){r.status="formal_provider_role_unverified";return r;}
 // Exact native getter only returns the already existing menu interface; no prepare/setter.
 using Get=void*(*)(void*);void*menuInterface=((Get)fn)(pin);r.provider=true;
 if((uintptr_t)menuInterface!=(list?list+0xc8:0)){r.status="formal_provider_and_cache_identity_disagree";return r;}
 if(prepare){
  if(!expected||!guard||!r.currentKnown||r.binding!=expected->binding||r.wrapperVT!=expected->wrapperVT||r.current!=expected->current||r.filterRole!=expected->filterRole||r.display!=expected->display){r.status="typed_route_changed_before_prepare_no_call";return r;}
  uintptr_t prepareFn=0,primaryPrepare=0;
  if(!prepareProfile(b)||!nativeWindowContextRead(providerVT+0x38,&prepareFn,8)||prepareFn!=b+0x46d3710||!nativeWindowContextRead(primaryVT+0x230,&primaryPrepare,8)||primaryPrepare!=b+0x35597c0){r.status="formal_menu_prepare_ABI_unverified_no_call";return r;}
  if(!guard()){r.status="prepare_context_or_known_MIDI_precommit_changed_no_call";return r;}
  wchar_t journalPath[1024]{};swprintf_s(journalPath,L"%lscontrol-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,journalPath,L"ab");
  if(!j){r.status="prepare_journal_unavailable_no_call";return r;}
  bool durable=fprintf(j,"{\"request\":%llu,\"kind\":\"routing_UI_cache_prepare\",\"phase\":\"before\",\"binding_diagnostic\":\"%llx\",\"native_current_id\":%d,\"key\":\"%s\"}\n",requestId,(unsigned long long)r.binding,r.current,key)>0&&fflush(j)==0&&_commit(_fileno(j))==0;
  if(!durable){fclose(j);r.status="prepare_write_ahead_not_durable_no_call";return r;}
  // Exact formal menu provider method, obtained by QI. It builds UI option cache;
  // not a bus selector, native history command, generic address or GUI gesture.
  r.preparationAttempted=true;using Prepare=void(*)(void*);((Prepare)prepareFn)(pin);
  int32_t currentAfter=0,filterAfter=0;uintptr_t vtAfter=0,listAfter=0;char displayAfter[1024]{};bool displayWhole=false;
  bool preserved=guard()&&nativeWindowContextRead((uintptr_t)p,&vtAfter,8)&&vtAfter==r.wrapperVT&&nativeWindowContextRead(r.binding+0x40,&currentAfter,4)&&currentAfter==r.current&&nativeWindowContextRead(r.binding+0xa0,&filterAfter,4)&&filterAfter==r.filterRole&&nativeWindowContextRead(r.binding+0x58,&listAfter,8)&&instrumentLoadDisplay(p,displayAfter,sizeof(displayAfter),&displayWhole)&&displayWhole&&r.display==displayAfter;
  fprintf(j,"{\"request\":%llu,\"kind\":\"routing_UI_cache_prepare\",\"phase\":\"complete\",\"prepare_called\":true,\"current_route_and_context_unchanged\":%s}\n",requestId,preserved?"true":"false");fflush(j);_commit(_fileno(j));fclose(j);
  if(!preserved){r.status="prepare_current_route_or_context_changed_inspect_no_retry";return r;}
  list=listAfter;menuInterface=((Get)fn)(pin);
  if((uintptr_t)menuInterface!=(list?list+0xc8:0)){r.status="prepared_provider_cache_identity_disagree";return r;}
 }

 r.menu=list;r.options=readRoutingBindingOptions(memory,r.binding,true);for(auto&q:r.options.items)r.itemStates.push_back(itemState(memory,q));
 auto second=readRoutingBindingOptions(memory,r.binding,true);int32_t after=0;uintptr_t afterVT=0,afterList=0;
 r.stable=nativeWindowContextRead((uintptr_t)p,&afterVT,8)&&afterVT==r.wrapperVT&&nativeWindowContextRead(r.binding+0x40,&after,4)&&after==r.current&&nativeWindowContextRead(r.binding+0x58,&afterList,8)&&afterList==list&&same(r.options,second);
 if(r.stable)for(size_t i=0;i<r.options.items.size();++i){auto next=itemState(memory,r.options.items[i]);auto old=r.itemStates[i];r.stable=r.stable&&next.known==old.known&&next.enabled==old.enabled&&next.separator==old.separator&&next.nativeKind==old.nativeKind&&next.selectable==old.selectable;}
 r.status=r.stable?(r.options.status?r.options.status:"unassessed"):"routing_binding_or_options_changed";return r;
}
static void wide(FILE*f,const std::u16string&s){fputc('"',f);for(char16_t c:s){if(c=='"'||c=='\\'){fputc('\\',f);fputc((char)c,f);}else if(c>=32&&c<127)fputc((char)c,f);else fprintf(f,"\\u%04x",(unsigned)c);}fputc('"',f);}
static void emit(FILE*f,const Row&r,uintptr_t image){
 fputs("{\"key\":",f);jsonString(f,r.key.c_str());fputs(",\"status\":",f);jsonString(f,r.status.c_str());
 fprintf(f,",\"parameter_available\":%s,\"typed_binding_role_verified\":%s,\"formal_provider_acquired\":%s,\"binding_and_cache_stable\":%s,\"wrapper_vtable_rva\":\"%llx\",\"native_current_id\":",r.available?"true":"false",r.role?"true":"false",r.provider?"true":"false",r.stable?"true":"false",(unsigned long long)(r.wrapperVT>=image?r.wrapperVT-image:0));
 if(r.currentKnown)fprintf(f,"%d",r.current);else fputs("null",f);fputs(",\"current_display\":",f);if(r.currentKnown)emitUtf8(f,r.display.c_str());else fputs("null",f);
 fprintf(f,",\"slot_role_filter_diagnostic\":%d,\"native_ID_mode\":%s,\"cache_prepared\":%s,\"cache_available\":%s,\"cache_truncated\":%s,\"current_matched_in_cache\":%s,\"options\":[",r.filterRole,(r.options.listFlags&1)?"true":"false",r.menu?"true":"false",r.options.available?"true":"false",r.options.truncated?"true":"false",r.options.selectedMatched?"true":"false");
 for(size_t i=0;i<r.options.items.size();++i){if(i)fputc(',',f);auto&q=r.options.items[i];fputs("{\"path\":[",f);for(size_t k=0;k<q.path.size();++k){if(k)fputc(',',f);fprintf(f,"%d",q.path[k]);}fputs("],\"native_id\":",f);if(q.idKnown)fprintf(f,"%d",q.id);else fputs("null",f);fputs(",\"display_name\":",f);if(q.nameKnown)wide(f,q.display);else fputs("null",f);fputs(",\"raw_flags\":",f);if(q.flagsKnown)fprintf(f,"%u",q.flags);else fputs("null",f);auto state=i<r.itemStates.size()?r.itemStates[i]:ItemState{};fprintf(f,",\"has_submenu\":%s,\"submenu_known\":%s,\"kind\":null,\"layout\":null,\"native_menu_item_kind\":%d,\"separator\":",q.submenuKnown&&q.submenu?"true":"false",q.submenuKnown?"true":"false",state.nativeKind);fputs(state.known?(state.separator?"true":"false"):"null",f);fputs(",\"enabled\":",f);fputs(state.known?(state.enabled?"true":"false"):"null",f);fputs(",\"selectable\":",f);fputs(state.known?(state.selectable?"true":"false"):"null",f);fprintf(f,",\"native_menu_predicates_verified\":%s,\"assignment_available\":%s}",state.known?"true":"false",state.known&&state.selectable?"true":"false");}
 fprintf(f,"],\"option_tree_token\":\"%016llx\",\"destination_kind_layout_selectability_verified\":false}",(unsigned long long)treeToken(r.options));
}
}
static void inspectMixerRoutingDestinations(FILE*f,void*channels,const char*op,unsigned long long requestId=0,const mixer_routing_provider::ScopedOwnedPluginReceiptPermit*receiptPermit=nullptr){
 bool prepare=op&&!strncmp(op,"prepare_mixer_routing_destinations:",35);char canonical[513]{};if(!op||strlen(op)>512){controlError(f,"invalid_mixer_routing_destination_request");return;}strcpy_s(canonical,op);if(prepare)memcpy(canonical,"inspect",7);
 using namespace mixer_routing_provider;unsigned pid=0,serial=0;unsigned long long root=0,epoch=0;char route[8]{};int sendSlot=-1,end=0;
 if(strlen(op)>512||sscanf(canonical,"inspect_mixer_routing_destinations:expected_pid=%u:expected_active_root=%llx:track_id=%llx-%u:route=%7[a-z]:slot=%d%n",&pid,&root,&epoch,&serial,route,&sendSlot,&end)!=6||op[end]||!pid||!root||!epoch||!serial||sendSlot<0||sendSlot>7||(strcmp(route,"input")&&strcmp(route,"output")&&strcmp(route,"send"))||(strcmp(route,"send")&&sendSlot)){controlError(f,"invalid_mixer_routing_destination_request");return;}
 if(pid!=GetCurrentProcessId()||epoch!=controlEpoch){controlError(f,"routing_destination_session_changed");return;}
 NativeProjectActivationRuntime runtime;auto first=runtime.snapshot();auto broker=runtime.brokerRoot();auto check=runtime.snapshot();
 if(!nativeActivationSameRegistry(first,check)||!runtime.brokerAvailable()||first.activeRoot!=root||broker!=root||first.busy||first.blocked){controlError(f,"routing_destination_active_project_changed");return;}
 ProjectRoles owner;if(!owner.acquire(root)){controlError(f,"routing_destination_formal_root_or_canonical_identity_mismatch");return;}BridgeUnknown*project=owner.root;void*channel=pluginResolveChannel(channels,serial);if(!channel){controlError(f,"routing_destination_channel_unavailable");return;}
 const char*historyError=nullptr;void*history=checkedProjectHistory(project,&historyError);using Entry=void*(*)(void*);using Busy=bool(*)(void*);
 if(!history){controlError(f,historyError?historyError:"routing_destination_history_unavailable");return;}if(bridge_edit::historyBusy(slot<Busy>(history,14)(history))){controlError(f,"routing_destination_history_busy");return;}void*top=bridge_edit::top<Entry>(history);
 uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);auto*dos=(IMAGE_DOS_HEADER*)image;auto*nt=(IMAGE_NT_HEADERS64*)(image+dos->e_lfanew);RouteRead memory{copy,nullptr,image,nt->OptionalHeader.SizeOfImage,true};
 std::vector<Row>rows;const char*sendKeys[]={"outputBus","inputBus","bus","destination","target","sendDestination","routingTarget","effectType","routing","busName","sendBus","busID"};
 if(!strcmp(route,"send")){for(auto key:sendKeys){char scoped[64];sprintf_s(scoped,"Sends[%d]:%s",sendSlot,key);rows.push_back(inspect(channel,scoped,memory));}}
 else rows.push_back(inspect(channel,!strcmp(route,"input")?"inputBus":"outputBus",memory));
 bool preparationAttempted=false,preparationVerified=!prepare;std::string preparedKey,preparationError;project_part_repeat::Census midiBefore,midiAfter;
 if(prepare){
  if(!pendingAllowed(receiptPermit))preparationError="finish_pending_receipts_before_UI_cache_prepare";
  else{midiBefore=project_part_repeat::census(project,(const unsigned char*)image);if(!midiBefore.complete)preparationError=midiBefore.error?midiBefore.error:"complete_known_MIDI_snapshot_required_before_prepare";}
  std::vector<const Row*>unique;if(preparationError.empty())for(auto&r:rows)if(r.role&&r.currentKnown){bool duplicate=false;for(auto*old:unique)duplicate|=old->binding==r.binding;if(!duplicate)unique.push_back(&r);}
  if(preparationError.empty()&&unique.size()!=1)preparationError=unique.empty()?"no_supported_typed_routing_binding_to_prepare":"multiple_distinct_typed_routing_bindings_inspect_before_prepare";
  if(preparationError.empty()){
   Row expected=*unique[0];preparedKey=expected.key;
   // Reuse this operation's complete read-only baseline. The final census below
   // proves known MIDI preservation across Prepare and its typed postchecks;
   // both guard calls still freshly verify owner/history/channel identity.
   auto guard=[&]{auto now=runtime.snapshot();return pendingAllowed(receiptPermit)&&owner.current()&&nativeActivationSameRegistry(first,now)&&runtime.brokerMatches(root)&&checkedProjectHistory(project,&historyError)==history&&!bridge_edit::historyBusy(slot<Busy>(history,14)(history))&&bridge_edit::top<Entry>(history)==top&&pluginResolveChannel(channels,serial)==channel;};
   Row prepared=inspect(channel,expected.key.c_str(),memory,true,&expected,guard,requestId);preparationAttempted=prepared.preparationAttempted;preparationVerified=prepared.preparationAttempted&&prepared.stable&&prepared.currentKnown&&prepared.current==expected.current&&prepared.binding==expected.binding&&prepared.display==expected.display;
   if(!preparationVerified)preparationError=prepared.status;
   midiAfter=project_part_repeat::census(project,(const unsigned char*)image);preparationVerified=preparationVerified&&project_part_repeat::same(midiBefore,midiAfter);
   if(!preparationVerified&&preparationError.empty())preparationError="known_MIDI_payload_changed_after_prepare";
   for(auto&r:rows)r=inspect(channel,r.key.c_str(),memory);
  }
 }
 auto tail=runtime.snapshot();bool stable=owner.current()&&nativeActivationSameRegistry(first,tail)&&runtime.brokerMatches(root)&&checkedProjectHistory(project,&historyError)==history&&!bridge_edit::historyBusy(slot<Busy>(history,14)(history))&&bridge_edit::top<Entry>(history)==top;
 stable=stable&&preparationVerified&&(!prepare||pendingAllowed(receiptPermit));
 bool typed=false,cache=false,complete=stable;for(auto&r:rows)if(r.role){typed=true;cache|=r.options.available;complete&=r.stable&&r.options.available&&!r.options.truncated&&!r.options.items.empty()&&r.options.selectedMatched;for(auto&q:r.options.items)complete&=q.idKnown&&q.nameKnown&&q.submenuKnown;}
 fprintf(f,"\"read_only\":%s,\"UI_cache_preparation_requested\":%s,\"ui_cache_preparation_attempted\":%s,\"controlled_project_state_unchanged\":%s,\"known_MIDI_payload_snapshot_unchanged\":%s,\"prepared_parameter_key\":",prepare?"false":"true",prepare?"true":"false",preparationAttempted?"true":"false",preparationVerified?"true":"false",prepare&&preparationVerified?"true":"false");jsonString(f,preparedKey.empty()?nullptr:preparedKey.c_str());fprintf(f,",\"menu_preparation_called\":%s",preparationAttempted?"true":"false");fputs(",\"preparation_error\":",f);jsonString(f,preparationError.empty()?nullptr:preparationError.c_str());fputc(',',f);
 fprintf(f,"\"ok\":%s,\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"route\":",stable?"true":"false",root,epoch,serial);jsonString(f,route);fprintf(f,",\"slot\":%d,\"same_project_and_history_verified\":%s,\"typed_provider_found\":%s,\"cached_options_available\":%s,\"enumeration_complete\":%s,\"parameters\":[",sendSlot,stable?"true":"false",typed?"true":"false",cache?"true":"false",typed&&complete?"true":"false");
 for(size_t i=0;i<rows.size();++i){if(i)fputc(',',f);emit(f,rows[i],image);}fputs("],\"source\":\"owned_HostParameter_exact_VSTBusValue_formal_QI_menu_provider_cached_tree\",\"routing_setter_called\":false,\"project_writes\":0,\"destination_assignment_available\":false,\"empty_cache_means_zero_options\":false,\"raw_float_is_destination_id\":false,\"error\":",f);jsonString(f,stable?nullptr:"project_or_history_changed_during_read");fputc('}',f);
}
