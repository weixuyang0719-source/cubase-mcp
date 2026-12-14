#pragma once
#include "note-expression-edit-transaction.hpp"
#include "note-expression-point-fields-pins.hpp"
namespace note_expression_fields {
using namespace note_expression_values;
struct Edit {Item leaf;double expectedNative=0,seconds=0;bool time=false,value=false;note_expression_time::Result mapping;};
struct Plan {note_expression_edit::Scope scope;std::vector<Edit> edits;};
static bool parse(const char*arg,Plan&p){unsigned long long root=0,part=0;char path[128]{};int used=0;std::string bodyText;
 /* build 45: was 64 rows in a 14000-byte buffer; now any count up to the request ceiling, same grammar */
 {const char*fieldsAt=arg?strstr(arg,":fields="):nullptr;
  if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||!fieldsAt||sscanf(arg,"expected_pid=%u:expected_root=%llx:part_path=%127[^:]:part_id=%llx:shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_mode_unqualified%n",&p.scope.pid,&root,path,&part,&used)!=4||!used||arg+used!=fieldsAt)return false;
  bodyText.assign(fieldsAt+8);if(bodyText.empty()||bodyText.find(':')!=std::string::npos)return false;}
 if(!root||!part||p.scope.pid!=GetCurrentProcessId())return false;
 std::vector<char> bodyBuf(bodyText.begin(),bodyText.end());bodyBuf.push_back(0);char*body=bodyBuf.data();std::unordered_set<uintptr_t> seenIds,seenNotes;
 p.scope.root=root;p.scope.part=part;char selector[200];snprintf(selector,sizeof(selector),"part_path=%s:part_id=%llx",path,part);if(!midiNoteReadArgument(selector,&p.scope.selector))return false;
 char prefix[360];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:part_path=%s:part_id=%llx:shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_mode_unqualified:fields=",p.scope.pid,root,path,part);std::string canonical=prefix;
 char*row=body;while(row&&*row){if(p.edits.size()>=size_t(bridge_ceiling::kRequestItems))return false;auto*next=strchr(row,';');if(next)*next=0;unsigned long long note=0,id=0,old=0,native=0;unsigned parameter=0;char value[18]{},time[18]{};int n=0;
 if(sscanf(row,"%llx,%llx,%u,%16llx,%16llx,%17[^,],%17s%n",&note,&id,&parameter,&old,&native,value,time,&n)!=7||!n||row[n]||!note||!id)return false;
 Edit e;e.leaf.note=note;e.leaf.id=id;e.leaf.parameter=parameter;memcpy(&e.leaf.expected,&old,8);memcpy(&e.expectedNative,&native,8);e.leaf.value=e.leaf.expected;
 if(!unit(e.leaf.expected)||!std::isfinite(e.expectedNative))return false;
 auto token=[](const char*s,double&out){if(strlen(s)!=16)return false;for(int k=0;k<16;++k)if(!((s[k]>='0'&&s[k]<='9')||(s[k]>='a'&&s[k]<='f')))return false;unsigned long long b=0;sscanf(s,"%llx",&b);memcpy(&out,&b,8);return std::isfinite(out);};
 e.value=strcmp(value,"-")!=0;e.time=strcmp(time,"-")!=0;if(!e.time&&!e.value)return false;if(e.value&&(!token(value,e.leaf.value)||!unit(e.leaf.value)||bits(e.leaf.value)==old))return false;if(e.time&&!token(time,e.seconds))return false;
 if(!seenIds.insert((uintptr_t)id).second)return false;
 char fixed[220];snprintf(fixed,sizeof(fixed),"%llx,%llx,%u,%016llx,%016llx,%s,%s",note,id,parameter,old,native,value,time);if(!p.edits.empty())canonical+=';';canonical+=fixed;p.edits.push_back(e);
 if(seenNotes.insert((uintptr_t)note).second)p.scope.note_ids.push_back(note);if(next&&!next[1])return false;row=next?next+1:nullptr;
 }return !p.edits.empty()&&canonical==arg;
}
static bool qualify(Plan&p,State&s){Request r;for(auto&e:p.edits)r.items[r.count++]=e.leaf;if(!note_expression_values::qualify(r,s.before))return false;
 for(size_t j=0;j<p.edits.size();++j){auto&e=p.edits[j];e.leaf.owner=r.items[j].owner;bool found=false;for(auto&x:s.before.points)if(x.id==e.leaf.id){found=bits(x.native)==bits(e.expectedNative)&&x.timeRead;}if(!found)return false;}return true;}
static bool commandPlan(BridgeUnknown*ep,const Plan&p,const unsigned char*h){using note_expression_census::field;uintptr_t macro=0,vt=0,node=0,tail=0;int count=0;uint16_t policy=0;int expected=0;for(auto&e:p.edits)expected+=e.value+e.time;
 if(!field((uintptr_t)ep,0x28,macro)||!macro||!field(macro,0,vt)||vt!=(uintptr_t)h+0x5ee1460||!field(macro+0x30,0,vt)||vt!=(uintptr_t)h+0x5f36738||!field(macro+0x30,0x10,count)||count!=expected||!field(macro+0x30,0x14,policy)||policy!=1||!field(macro+0x30,0x18,node)||!field(macro+0x30,0x20,tail))return false;
 std::vector<uintptr_t>seen;uintptr_t last=0;for(int pass=0;pass<2;++pass)for(auto&e:p.edits){if(!(pass?e.time:e.value))continue;uintptr_t cmd=0,target=0,owner=0,worker=0;uint16_t flags=0;double value=0;int fieldId=0;
 if(!node||std::find(seen.begin(),seen.end(),node)!=seen.end())return false;seen.push_back(node);
 if(!field(node,8,cmd)||!field(cmd,0,vt)||vt!=(uintptr_t)h+(pass?0x61d1bd0:0x5ed4ff8)||!field(vt,25*8,worker)||worker!=(uintptr_t)h+(pass?0x3171b20:0x1b75b30)||!field(cmd,0x20,flags)||flags!=1||!field(cmd,0x28,target)||target!=e.leaf.id-0x20||!field(cmd,0x30,owner)||owner!=e.leaf.owner)return false;
 if(pass){if(!field(cmd,0x38,value)||bits(value)!=bits(e.mapping.targetLocal))return false;}else if(!field(cmd,0x38,fieldId)||fieldId!=6||!field(cmd,0x40,value)||bits(value)!=bits(e.leaf.value))return false;
 last=node;if(!field(node,0,node))return false;}return !node&&last==tail;
}
static MidiNoteBatchStage stage(Plan&p,State&s,BridgeUnknown*const*notes,BridgeUnknown*partContext,BridgeUnknown*edit,const unsigned char*h){MidiNoteBatchStage out;out.error="NE_fields_formal_stage_failed";
 if(!noteExpressionFieldsBinary(h)||!noteExpressionValuesBinary(h)||!midiNoteTimeBinary(h)||!midiNoteTimeEditModeZero(edit,h))return out;
 struct Held{BridgeUnknown*leaf=nullptr,*ctx=nullptr,*primary=nullptr;};std::vector<Held>held(p.edits.size());auto cleanup=[&](){for(auto&x:held){if(x.primary)x.primary->release();if(x.ctx)x.ctx->release();if(x.leaf)x.leaf->release();}};unsigned char iid[16];memcpy(iid,h+0x7794438,16);
 for(size_t j=0;j<p.edits.size();++j){auto&e=p.edits[j];auto&x=held[j];size_t ni=std::find(p.scope.note_ids.begin(),p.scope.note_ids.end(),e.leaf.note)-p.scope.note_ids.begin();uintptr_t vt=0,owner=0,get=0,set=0;
 if(!resolve(notes[ni],partContext,e.leaf,s.before,h,&x.leaf,&x.ctx)||!midiEventValueContext(x.ctx,h)||x.ctx->query(iid,(void**)&x.primary)!=OK||!x.primary||!note_expression_census::field((uintptr_t)x.primary,0,vt)||vt!=(uintptr_t)h+0x61d4d78||!note_expression_census::field((uintptr_t)x.primary,0x30,owner)||owner!=e.leaf.owner){cleanup();return out;}
 if(e.time){if(!note_expression_census::field((uintptr_t)x.leaf,0,vt)||vt!=(uintptr_t)h+0x5f3ebe0||!note_expression_census::field(vt,20*8,get)||get!=(uintptr_t)h+0x31a8d80||!note_expression_census::field(vt,21*8,set)||set!=(uintptr_t)h+0x31a8e30){cleanup();return out;}double formal=((double(*)(void*,void*))get)(x.leaf,x.ctx);note_expression_time_native::MappingOps ops((uintptr_t)x.primary,h);e.mapping=note_expression_time::qualify(e.expectedNative,formal,e.seconds,ops);if(!e.mapping.available||bits(e.mapping.targetLocal)==bits(e.expectedNative)){cleanup();return out;}}
 }
 auto values=std::make_shared<State>();*values->before.part=*s.before.part;values->before.notes=s.before.notes;values->before.points=s.before.points;values->before.complete=s.before.complete;std::vector<uintptr_t>owners;std::vector<BridgeUnknown*>valueNotes;
 for(auto&e:p.edits)if(e.value){values->request.items[values->request.count++]=e.leaf;if(std::find(owners.begin(),owners.end(),e.leaf.note)==owners.end()){owners.push_back(e.leaf.note);valueNotes.push_back(notes[std::find(p.scope.note_ids.begin(),p.scope.note_ids.end(),e.leaf.note)-p.scope.note_ids.begin()]);}}
 if(values->request.count){auto z=note_expression_values::stage(values,valueNotes.data(),partContext,edit,h);if(z.error){cleanup();return z;}}
 else {BridgeUnknown*ep=nullptr;uintptr_t vt=0,macro=1;bool ok=edit->query(iid,(void**)&ep)==OK&&ep&&note_expression_census::field((uintptr_t)ep,0,vt)&&vt==(uintptr_t)h+0x61d3b68&&(uintptr_t)ep+0x10==(uintptr_t)edit&&note_expression_census::field((uintptr_t)ep,0x28,macro)&&!macro;if(ep)ep->release();if(!ok){cleanup();return out;}}
 for(size_t j=0;j<p.edits.size();++j)if(p.edits[j].time){auto&e=p.edits[j];auto&x=held[j];note_expression_time_native::MappingOps ops((uintptr_t)x.primary,h);double formal=slot<double(*)(void*,void*)>(x.leaf,20)(x.leaf,x.ctx);auto again=note_expression_time::qualify(e.expectedNative,formal,e.seconds,ops);if(!again.available||bits(again.targetLocal)!=bits(e.mapping.targetLocal)||!midiNoteTimeEditModeZero(edit,h)||slot<Result(*)(void*,void*,double,void*)>(x.leaf,21)(x.leaf,x.ctx,e.mapping.acceptedSeconds,edit)!=OK){cleanup();return out;}}
 BridgeUnknown*ep=nullptr;bool ok=edit->query(iid,(void**)&ep)==OK&&ep&&commandPlan(ep,p,h);if(ep)ep->release();cleanup();if(ok){out.error=nullptr;out.targets=(int)p.scope.note_ids.size();out.commands=0;for(auto&e:p.edits)out.commands+=e.value+e.time;}return out;
}
static bool effect(const Plan&p,const State&s,const note_expression_census::Frame&a){using namespace note_expression_census;Frame expected;*expected.part=*s.before.part;expected.notes=s.before.notes;expected.points=s.before.points;expected.complete=s.before.complete;
 for(auto&e:p.edits)for(auto&x:expected.points)if(x.id==e.leaf.id){if(e.value)x.value=e.leaf.value;if(e.time){x.native=e.mapping.targetLocal;x.scalar=e.mapping.acceptedSeconds;}}
 // Preserve every non-moved traversal position; moved leaves may cross siblings only.
 std::vector<uintptr_t>beforeOrder,afterOrder;auto moved=[&](uintptr_t id){for(auto&e:p.edits)if(e.time&&e.leaf.id==id)return true;return false;};for(auto&x:s.before.points)if(!moved(x.id))beforeOrder.push_back(x.id);for(auto&x:a.points)if(!moved(x.id))afterOrder.push_back(x.id);if(beforeOrder!=afterOrder||a.points.size()!=expected.points.size())return false;
 auto original=expected.points;expected.points.clear();std::vector<uintptr_t>seen;for(auto&actual:a.points){auto it=std::find_if(original.begin(),original.end(),[&](const Point&x){return x.id==actual.id;});if(it==original.end()||std::find(seen.begin(),seen.end(),actual.id)!=seen.end())return false;seen.push_back(actual.id);Point x=*it;if(x.parent>=0){auto parentId=original[x.parent].id;auto pos=std::find_if(a.points.begin(),a.points.end(),[&](const Point&z){return z.id==parentId;});if(pos==a.points.end())return false;x.parent=(int)(pos-a.points.begin());}expected.points.push_back(x);}return same(expected,a);
}
static void emit(FILE*f,const Plan&p,const note_expression_census::Frame&a){fputc('[',f);bool first=true;for(auto&e:p.edits)for(auto&x:a.points)if(x.id==e.leaf.id){if(!first)fputc(',',f);first=false;fprintf(f,"{\"note_id\":\"%llx\",\"point_id\":\"%llx\",\"native_parameter_u32\":%u,\"normalized_value\":%.17g,\"stored_native_position\":%.17g,\"formal_context_scalar\":%.17g,\"time_changed\":%s,\"accepted_project_seconds\":",(unsigned long long)e.leaf.note,(unsigned long long)x.id,e.leaf.parameter,x.value,x.native,x.scalar,e.time?"true":"false");if(e.time)fprintf(f,"%.17g",e.mapping.acceptedSeconds);else fputs("null",f);fputc('}',f);}fputc(']',f);}
static void run(FILE*f,unsigned long long requestId,const char*arg){auto p=std::make_shared<Plan>();if(!parse(arg,*p)){controlError(f,"exact_existing_NE_fields_CAS_and_storage_mode_acknowledgement_required");return;}note_expression_edit::Callbacks cb;cb.qualify=[p](State&s){return qualify(*p,s);};cb.stage=[p](State&s,BridgeUnknown*const*n,BridgeUnknown*c,BridgeUnknown*e,const unsigned char*h){return stage(*p,s,n,c,e,h);};cb.effect=[p](const State&s,const note_expression_census::Frame&a){return effect(*p,s,a);};cb.emit=[p](FILE*f,const note_expression_census::Frame&a){emit(f,*p,a);};cb.units="normalized value and qualified project seconds; native parameter is not VST3 typeID";cb.scope="diagnostic existing NE storage time/value; all mode/flags/attributes preserved; continuous/acoustic semantics unqualified";note_expression_edit::run(f,requestId,p->scope,cb);}
}
