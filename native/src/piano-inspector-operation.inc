#include "inspector-provider.hpp"
#include "inspector-pins.hpp"
#include "inspector-transpose-config-pins.hpp"
#include "inspector-transpose-config-core.hpp"
// Included after piano-named-operation.inc. Formal providers may lazily initialize UI caches.
namespace piano_inspector_native {
using namespace piano_inspector_provider;
struct Native {
 uintptr_t base=0;const char*key=nullptr,*error=nullptr;uintptr_t binding=0,observedVtable=0,getter=0,minimum=0,maximum=0;uint32_t observedId=0;
 bool read(uintptr_t p,uintptr_t&v){return nativeWindowContextRead(p,&v,8);}
 bool controllerRole(uintptr_t c){uintptr_t vt=0,fn=0;return read(c,vt)&&
  ((vt==base+0x5ef8e08&&read(vt+0x20,fn)&&fn==base+0x1a675b0)||
   (vt==base+0x5f04c68&&read(vt+0x20,fn)&&fn==base+0x1a9c8f0));}
 uintptr_t lookup(uintptr_t c,const char*n){key=n;error=nullptr;binding=observedVtable=getter=minimum=maximum=0;observedId=0;uintptr_t vt=0,fn=0;if(!controllerRole(c)||!read(c,vt)||!read(vt+0x20,fn))return 0;return ((uintptr_t(*)(void*,const char*))fn)((void*)c,n);}
 bool value(uintptr_t p,Value&v){uintptr_t fn=0,min=0,max=0;v.binding=p;binding=p;
  if(!read(p,v.vtable)){error="binding_vtable_unreadable";return false;}observedVtable=v.vtable;
  if(!nativeWindowContextRead(p+0x24,&v.id,4)){error="binding_id_unreadable";return false;}observedId=v.id;
  if(!read(v.vtable+0xe0,fn)){error="integer_getter_unreadable";return false;}getter=fn;
  if(!read(v.vtable+0xe8,min)){error="minimum_getter_unreadable";return false;}minimum=min;
  if(!read(v.vtable+0xf8,max)){error="maximum_getter_unreadable";return false;}maximum=max;
  bool plain=fn==base+0x455bb30&&min==base+0x455bb80&&max==base+0x455bbc0;
  bool boolean=fn==base+0x4559080&&min==base+0x4559090&&max==base+0x45590b0;
  bool pitch=v.vtable==base+0x5ee28c0&&fn==base+0x1a9d4d0&&min==base+0x1a9d520&&max==base+0x1a9d550;
  // Original Inspector ScaleNumberValue uses a dynamic registry-backed GetMax.
  // Restrict this family to its exact class, registered scale IDs and getters.
  bool scaleEnum=v.vtable==base+0x5f0cf18&&(v.id==1006||v.id==1008)&&fn==base+0x455bb30&&min==base+0x455bb80&&max==base+0x4499980;
  if(!plain&&!boolean&&!pitch&&!scaleEnum){error="integer_minimum_maximum_profile_unrecognized";return false;}
  v.integer=((int32_t(*)(void*))fn)((void*)p);v.boolean=boolean;
  // Use original virtual range getters: PitchValue has different storage from
  // the base IntegerValue, so base-field offsets would fabricate its limits.
  v.minimum=((int32_t(*)(void*))min)((void*)p);v.maximum=((int32_t(*)(void*))max)((void*)p);v.rangeKnown=v.minimum<=v.maximum;
  // Native enum models can legitimately expose an unselected sentinel. Reading
  // that actual integer is independent of whether it is a writable menu option.
  v.known=true;return true;}
};
// No writer is registered by this development file yet. The read and provider
// acquisition contract is implemented first, before music-changing notifications.
struct Providers {
 BridgeUnknown*inspector=nullptr,*length=nullptr,*transpose=nullptr;
 ~Providers(){if(transpose)transpose->release();if(length)length->release();if(inspector)inspector->release();}
 bool acquire(piano_named_native::Context&c){
  uintptr_t vt=0,fn=0;Native n{c.b};
  // MKey::slot2b0 returns a generic Inspector WINDOW, not the MIDI
  // Inspector controller. Acquire the original model role via slot2a0;
  // its first virtual returns the actual retained-by-unit IController.
  if(!c.fresh()||!n.read(c.source.unit,vt)||vt!=c.b+0x5f17160||!n.read(vt+0x2a0,fn)||fn!=c.b+0x1a577f0){c.error="formal_MKey_Inspector_model_role_getter_unverified";return false;}
  uintptr_t role=((uintptr_t(*)(void*))fn)((void*)c.source.unit);
  if(!role||!c.fresh()||!n.read(role,vt)||vt!=c.b+0x5f175d8||!n.read(vt,fn)||fn!=c.b+0x1a57810){c.error="formal_MKey_Inspector_model_role_unverified";return false;}
  uintptr_t controller=((uintptr_t(*)(void*))fn)((void*)role);
  if(!controller||controller<0x10||!c.fresh()){c.error="formal_current_MIDI_Inspector_controller_unavailable";return false;}
  uintptr_t p=controller-0x10;
  if(!n.read(p,vt)||vt!=c.b+0x5ef5b40||!n.read(controller,vt)||vt!=c.b+0x5ef5c08||!n.read(vt+0x30,fn)||fn!=c.b+0x1a5b590){c.error="formal_MIDI_Inspector_controller_identity_unverified";return false;}
  inspector=(BridgeUnknown*)p;inspector->addRef();
  auto lookup=(uintptr_t(*)(void*,const char*))fn;
  uintptr_t l=lookup((void*)(p+0x10),"lengthController"),t=lookup((void*)(p+0x10),"transposeController");
  // Use the actual IController role, never substitute its canonical primary.
  if(!n.controllerRole(l)||!n.controllerRole(t))return false;
  length=(BridgeUnknown*)l;transpose=(BridgeUnknown*)t;length->addRef();transpose->addRef();
  return c.fresh();
 }
};
struct State{Native diagnostic;Group length,transpose;unsigned char legatoPreference=0;std::string token;bool complete=false;};
static bool same(const State&a,const State&b){return a.complete&&b.complete&&piano_inspector_provider::same(a.length,b.length)&&piano_inspector_provider::same(a.transpose,b.transpose)&&a.legatoPreference==b.legatoPreference;}
static bool captureState(piano_named_native::Context&c,Providers&p,State&s){
 s={};Native backend{c.b};Group l,t;uintptr_t pref=0;
 if(!c.fresh()||!capture(backend,(uintptr_t)p.length,lengthKeys,6,s.length)||!capture(backend,(uintptr_t)p.transpose,transposeKeys,10,s.transpose)||!backend.read(c.b+0x76e2ac0,pref)||!pref||!nativeWindowContextRead(pref+0x38,&s.legatoPreference,1)||s.legatoPreference>1||!capture(backend,(uintptr_t)p.length,lengthKeys,6,l)||!capture(backend,(uintptr_t)p.transpose,transposeKeys,10,t)||!piano_inspector_provider::same(s.length,l)||!piano_inspector_provider::same(s.transpose,t)||!c.fresh()){s.diagnostic=backend;return false;}
 if(s.length.values[1].integer!=s.legatoPreference)return false;
 std::string bytes="Cubase15-PianoInspector-configuration-v1";auto add=[&](const void*v,size_t n){bytes.append((const char*)v,n);};
 add(&c.pid,sizeof(c.pid));add(&c.root,sizeof(c.root));add(&c.source.unit,sizeof(c.source.unit));add(&c.request.view,sizeof(c.request.view));auto part=(uintptr_t)c.partPrimary;add(&part,sizeof(part));
 for(auto*g:{&s.length,&s.transpose}){add(&g->controller,sizeof(g->controller));for(unsigned i=0;i<g->count;++i){auto&v=g->values[i];add(&v.binding,sizeof(v.binding));add(&v.vtable,sizeof(v.vtable));add(&v.id,sizeof(v.id));add(&v.integer,sizeof(v.integer));add(&v.rangeKnown,sizeof(v.rangeKnown));add(&v.minimum,sizeof(v.minimum));add(&v.maximum,sizeof(v.maximum));add(&v.boolean,sizeof(v.boolean));}}add(&pref,sizeof(pref));add(&s.legatoPreference,1);
 s.token=piano_time::digest(bytes);s.complete=!s.token.empty();return s.complete;
}
static bool transposeCatalogMatches(piano_named_native::Context&,const State&,const char*);
// Only keys whose ORIGINAL notification has no music action are eligible here.
// Overlap/sliding/process/freeze remain music transactions, never parameter writes.
static Value* configurationValue(State&s,const char*key){
 if(!strcmp(key,"transpose_highest_note"))return &s.transpose.values[1];
 if(!strcmp(key,"transpose_lowest_note"))return &s.transpose.values[2];
 if(!strcmp(key,"transpose_new_root"))return &s.transpose.values[5];
 if(!strcmp(key,"transpose_new_scale"))return &s.transpose.values[6];
 if(!strcmp(key,"transpose_current_root"))return &s.transpose.values[7];
 if(!strcmp(key,"transpose_current_scale"))return &s.transpose.values[8];
 if(!strcmp(key,"transpose_semitones"))return &s.transpose.values[0];
 if(!strcmp(key,"transpose_range_enabled"))return &s.transpose.values[3];
 if(!strcmp(key,"transpose_scale_correction_enabled"))return &s.transpose.values[4];
 if(!strcmp(key,"extend_to_next_selected"))return &s.length.values[1];return nullptr;
}
static bool ordinarySetter(piano_named_native::Context&c,const Value&v,int32_t target,bool execute){uintptr_t secondary=0,fn=0,set=0;
 if(!c.fresh()||!v.known||!v.rangeKnown||v.integer<v.minimum||v.integer>v.maximum||target<v.minimum||target>v.maximum||!nativeWindowContextRead(v.binding+0x10,&secondary,8)||!nativeWindowContextRead(secondary+0x30,&fn,8)||fn!=c.b+0x45595f0||!nativeWindowContextRead(v.vtable+0xd8,&set,8)||(set!=c.b+(v.boolean?0x4559040:0x455bb40)&&!((v.vtable==c.b+0x5ee28c0&&(v.id==1001||v.id==1002)&&set==c.b+0x1a9d4e0||v.vtable==c.b+0x5f0cf18&&(v.id==1006||v.id==1008)&&set==c.b+0x44998c0)&&inspector_transpose_config_pins::profile(c.b,nativeWindowContextRead))))return false;
 if(execute)((void(*)(void*,int32_t))fn)((void*)(v.binding+0x10),target);return true;
}
static void emitGroup(FILE*f,const Group&g,const Key*keys){fprintf(f,"{\"complete\":%s,\"controller_token\":\"%llx\",\"primary_token\":\"%llx\",\"parameters\":[",g.complete?"true":"false",(unsigned long long)g.controller,(unsigned long long)g.primary);
 for(unsigned i=0;i<g.count;++i){if(i)fputc(',',f);auto&v=g.values[i];fputs("{\"name\":",f);jsonString(f,keys[i].name);fprintf(f,",\"id\":%u,\"binding_token\":\"%llx\",\"value_known\":%s,\"integer\":%d,\"range_known\":%s,\"minimum\":%d,\"maximum\":%d}",v.id,(unsigned long long)v.binding,v.known?"true":"false",v.integer,v.rangeKnown?"true":"false",v.minimum,v.maximum);}fputs("]}",f);}
static void emitState(FILE*f,const State&s){if(!s.complete){fputs("null",f);return;}fputs("{\"state_token\":",f);jsonString(f,s.token.c_str());fputs(",\"length\":",f);emitGroup(f,s.length,lengthKeys);fputs(",\"transpose\":",f);emitGroup(f,s.transpose,transposeKeys);fprintf(f,",\"native_legato_preference\":%u}",unsigned(s.legatoPreference));}
static bool journal(unsigned long long id,const char*phase,const State&s){wchar_t path[1024];swprintf_s(path,L"%lspiano-inspector-configuration-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");if(!j)return false;fprintf(j,"{\"request\":%llu,\"phase\":",id);jsonString(j,phase);fputs(",\"state\":",j);emitState(j,s);fputs("}\n",j);bool ok=pluginJournalCommit(j,ferror(j)?-1:0);fclose(j);return ok;}
static void setConfiguration(FILE*f,unsigned long long requestId,const char*arg,const char*expectedCatalog=nullptr){
 unsigned pid=0;unsigned long long root=0;int n=0;char expected[65]{},policy[24]{},values[256]{};
 if(!arg||sscanf(arg,"expected_pid=%u:expected_active_root=%llx:expected_state=%64[0-9a-f]:policy=%23[^:]:values=%255[^:]:%n",&pid,&root,expected,policy,values,&n)!=5||!n||strlen(expected)!=64||(strcmp(policy,"keep")&&strcmp(policy,"roundtrip_restore"))){controlError(f,"explicit_Inspector_configuration_state_policy_values_required");return;}
 char keys[4][64]{};int targets[4]{};unsigned count=0;char*cursor=values;
 while(cursor&&*cursor){if(count==4){controlError(f,"maximum_four_configuration_keys_no_submission");return;}char*next=strchr(cursor,';');if(next)*next++=0;int used=0;if(sscanf(cursor,"%63[^,],%d%n",keys[count],&targets[count],&used)!=2||cursor[used]){controlError(f,"exact_key_integer_pairs_required_no_submission");return;}for(unsigned i=0;i<count;++i)if(!strcmp(keys[i],keys[count])){controlError(f,"duplicate_configuration_key_no_submission");return;}++count;cursor=next;}
 piano_named_native::Context c;c.pid=pid;c.root=(uintptr_t)root;if(!count||!parseFormalEditorSelectionRequest(arg+n,false,c.request)||c.request.scope!=FormalSelectionScope::ExplicitPart||!c.acquire()||!piano_inspector_pins::profile(c.b,nativeWindowContextRead)){controlError(f,c.error?c.error:"current_Inspector_context_profile_required");return;}
 if(collectNativeOrdinaryEditPending().any()){controlError(f,"finish_pending_receipts_before_Inspector_configuration");return;}
 Providers p;State before,current,accepted,final;
 if(!p.acquire(c)||!captureState(c,p,before)||before.token!=expected){controlError(f,"fresh_exact_Inspector_configuration_state_required_no_submission");return;}
 bool extra=false;std::vector<std::pair<std::string,int>>ordered;for(unsigned i=0;i<count;++i){ordered.push_back({keys[i],targets[i]});extra|=!strcmp(keys[i],"transpose_highest_note")||!strcmp(keys[i],"transpose_lowest_note")||!strcmp(keys[i],"transpose_new_root")||!strcmp(keys[i],"transpose_new_scale")||!strcmp(keys[i],"transpose_current_root")||!strcmp(keys[i],"transpose_current_scale");}if((extra&&!expectedCatalog)||(expectedCatalog&&!transposeCatalogMatches(c,before,expectedCatalog))){controlError(f,"fresh_original_scale_catalog_required_before_extra_configuration_no_submission");return;}
 auto order=inspector_transpose_config_core::order(before.transpose.values[2].integer,before.transpose.values[1].integer,ordered);if(!order.available){controlError(f,"final_range_lowest_must_not_exceed_highest_no_submission");return;}if(order.swap&&(order.low<0||order.high<0||order.low>=4||order.high>=4||(unsigned)order.low>=count||(unsigned)order.high>=count)){controlError(f,"transpose_order_index_out_of_range_no_submission");return;}/* 52.1 gate: explicit bound before keys[]/targets[] */if(order.swap){char swap[64];strcpy_s(swap,keys[order.low]);strcpy_s(keys[order.low],keys[order.high]);strcpy_s(keys[order.high],swap);std::swap(targets[order.low],targets[order.high]);}
 for(unsigned i=0;i<count;++i){auto*v=configurationValue(before,keys[i]);if(!v||!ordinarySetter(c,*v,targets[i],false)){controlError(f,"whole_configuration_group_invalid_or_nonordinary_key_no_submission");return;}}
 if(!captureState(c,p,current)||!same(before,current)||!journal(requestId,"before",before)){controlError(f,"configuration_changed_or_journal_unavailable_no_submission");return;}
 unsigned sets=0,restores=0;bool ok=true,restored=false;const char*error=nullptr;accepted=final=current;
 auto apply=[&](const char*key,int target,bool restoring){if(expectedCatalog&&!transposeCatalogMatches(c,current,expectedCatalog)){error="original_scale_catalog_changed_no_parameter_replay";return false;}auto*v=configurationValue(current,key);if(v->integer==target)return true;State wanted=current;auto*w=configurationValue(wanted,key);w->integer=target;if(w->id==3001)wanted.legatoPreference=(unsigned char)target;
  if(!ordinarySetter(c,*v,target,true)){error="Inspector_setter_not_attempted_context_changed";return false;}if(restoring)++restores;else++sets;
  State actual;if(!captureState(c,p,actual)){final={};error="Inspector_post_set_state_unknown_no_replay";return false;}final=current=actual;
  if(!same(wanted,actual)){error="Inspector_parameter_group_changed_outside_authorized_values_no_replay";return false;}return journal(requestId,restoring?"restore_accepted":"set_accepted",current);
 };
 for(unsigned i=0;i<count&&ok;++i)ok=apply(keys[i],targets[i],false);accepted=current;
 if(ok&&!strcmp(policy,"roundtrip_restore")){State check;if(!captureState(c,p,check)||!same(current,check)){ok=false;error="Inspector_expected_after_changed_no_restore";}for(unsigned i=count;ok&&i>0;--i)ok=apply(keys[i-1],configurationValue(before,keys[i-1])->integer,true);restored=ok&&same(before,current);}
 if(ok){State check;if(!captureState(c,p,check)||!same(current,check)){ok=false;error="Inspector_final_state_unknown_or_changed";}else final=check;}
 fprintf(f,"\"ok\":%s,\"set_submissions\":%u,\"restore_submissions\":%u,\"submitted\":%s,\"exact_configuration_restored\":%s,\"music_action_called\":false,\"native_undo_used\":false,\"recovery_kind\":\"explicit_parameter_compensation_with_fresh_state_guard\",\"automatic_retry\":false,\"before\":",ok?"true":"false",sets,restores,sets?"true":"false",restored?"true":"false");emitState(f,before);fputs(",\"accepted\":",f);emitState(f,accepted);fputs(",\"final\":",f);emitState(f,final);fputs(",\"error\":",f);jsonString(f,error?error:ok?nullptr:"Inspector_configuration_journal_or_restore_failed");fputc('}',f);
}
static void inspect(FILE*f,const char*arg){
 unsigned pid=0;unsigned long long root=0;int n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_active_root=%llx:%n",&pid,&root,&n)!=2||!n){controlError(f,"explicit_current_pid_root_and_Part_view_required");return;}
 piano_named_native::Context c;c.pid=pid;c.root=(uintptr_t)root;
 if(!parseFormalEditorSelectionRequest(arg+n,false,c.request)||c.request.scope!=FormalSelectionScope::ExplicitPart||!c.acquire()||!piano_inspector_pins::profile(c.b,nativeWindowContextRead)){controlError(f,c.error?c.error:"explicit_Part_view_and_Inspector_binary_profile_required");return;}
 Providers providers;if(!providers.acquire(c)){controlError(f,"formal_current_Piano_Inspector_providers_unavailable");return;}
 State state;bool ok=captureState(c,providers,state);
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"formal_provider_preparation_may_initialize_UI_caches\":true,\"setters_called\":false,\"Inspector_primary_token\":\"%llx\",\"state\":",ok?"true":"false",(unsigned long long)providers.inspector);emitState(f,state);if(!ok){auto&d=state.diagnostic;fputs(",\"descriptor_diagnostic\":{\"cached_only_no_new_native_reads\":true,\"last_key\":",f);jsonString(f,d.key);fputs(",\"value_failure\":",f);jsonString(f,d.error);fprintf(f,",\"binding\":\"%llx\",\"vtable\":\"%llx\",\"getter\":\"%llx\",\"minimum_getter\":\"%llx\",\"maximum_getter\":\"%llx\",\"observed_id\":%u}",(unsigned long long)d.binding,(unsigned long long)d.observedVtable,(unsigned long long)d.getter,(unsigned long long)d.minimum,(unsigned long long)d.maximum,d.observedId);}fputs(",\"complete_all_Inspector_sections\":false,\"track_MIDI_Modifiers_not_this_Inspector_model\":true,\"error\":",f);if(ok)fputs("null",f);else jsonString(f,"Inspector_descriptor_or_scalar_frame_unstable_or_unreadable");fputc('}',f);
}
}
