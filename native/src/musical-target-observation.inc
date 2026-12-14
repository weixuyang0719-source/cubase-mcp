#pragma once
#include "bridge-edit-ambient.hpp"
// Compact projection of the existing EPI transaction, not a second executor.
struct MusicalTargetProtection {
 note_expression_census::NestedFrame nested;
 std::vector<unsigned char> contextBytes;
 std::vector<int> path;
 std::string digest,contextDigest;
 uintptr_t root=0,part=0,sharedData=0;
 unsigned pid=0,aliases=0;
 bool complete=false;
};
namespace musical_target_observation {
struct Bytes {
 std::vector<unsigned char> value;
 void add(const void*p,size_t n){auto b=static_cast<const unsigned char*>(p);value.insert(value.end(),b,b+n);}
 template<class T>void field(const T&v){add(&v,sizeof(v));}
 template<class T>void named(const char*,const T&v){field(v);}
 void namedBytes(const char*,const void*p,size_t n){add(p,n);}
};
struct Hash {
 BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;bool ok=false;
 Hash(){ok=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0;}
 ~Hash(){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);}
 Hash(const Hash&)=delete;Hash&operator=(const Hash&)=delete;
 void add(const void*p,size_t n){auto b=static_cast<const unsigned char*>(p);while(ok&&n){ULONG count=n>0xffffffffULL?0xffffffffUL:static_cast<ULONG>(n);ok=BCryptHashData(hash,const_cast<PUCHAR>(b),count,0)>=0;b+=count;n-=count;}}
 template<class T>void field(const T&v){add(&v,sizeof(v));}
 template<class T>void named(const char*,const T&v){field(v);}
 void namedBytes(const char*,const void*p,size_t n){add(p,n);}
 std::string finish(){unsigned char bytes[32]{};if(!ok||BCryptFinishHash(hash,bytes,32,0)<0)return {};char hex[65]{};for(int i=0;i<32;++i)sprintf_s(hex+2*i,3,"%02x",bytes[i]);return hex;}
};
template<class Sink>static void descriptor(Sink&s,const TimeRawDescriptor&d){s.field(d.kind);s.field(d.payload8);s.field(d.payload16);}
template<class Sink>static void context(Sink&s,const CorrectedTimeSnapshot&c){s.field(c.legacy.available);s.field(c.origin.observed);descriptor(s,c.legacy.descriptor58);descriptor(s,c.origin.descriptor88);s.field(c.origin.coordinate);}
template<class Sink>static void attributes(Sink&s,const note_native_attributes::Snapshot&a,bool semanticEmpty=false){
 bool empty=semanticEmpty&&note_expression_census::confirmedEmptyAttributes(a);
 s.named("a.owner",empty?uintptr_t(0):a.owner);s.named("a.vt",empty?uintptr_t(0):a.vt);s.named("a.storage",empty?uintptr_t(0):a.storage);s.named("a.capacity",empty?0:a.capacity);s.named("a.count",a.count);s.named("a.enumerated",a.enumerated);s.named("a.valuesComplete",a.valuesComplete);s.named("static_cast<uint64_t>(a.items.size())",static_cast<uint64_t>(a.items.size()));
 for(auto&x:a.items){s.named("x.id",x.id);s.named("x.vt",x.vt);s.named("x.key",x.key);s.named("x.type",x.type);s.named("x.raw",x.raw);s.named("x.kind",x.kind);s.named("x.header",x.header);s.named("x.complete",x.complete);}
}
template<class Sink>static void nested(Sink&s,const note_expression_census::NestedFrame&a,bool semanticEmptyNoteAttributes=true){
 s.named("a.complete",a.complete);s.named("static_cast<uint64_t>(a.notes.size())",static_cast<uint64_t>(a.notes.size()));s.named("static_cast<uint64_t>(a.points.size())",static_cast<uint64_t>(a.points.size()));
 for(auto&x:a.notes){s.named("x.id",x.id);s.named("x.contents",x.contents);s.named("x.attributes",semanticEmptyNoteAttributes&&note_expression_census::confirmedEmptyAttributes(x.attributeFrame)?uintptr_t(0):x.attributes);s.named("x.flags",x.flags);s.named("x.native",x.native);s.named("x.length",x.length);s.named("x.count",x.count);s.named("x.layoutRead",x.layoutRead);s.named("x.contentsComplete",x.contentsComplete);s.named("x.complete",x.complete);attributes(s,x.attributeFrame,semanticEmptyNoteAttributes);}
 for(auto&x:a.points){s.named("x.id",x.id);s.named("x.vt",x.vt);s.named("x.attributes",x.attributes);s.named("x.contents",x.contents);s.named("x.flags",x.flags);s.named("x.parent",x.parent);s.named("x.kind",x.kind);s.named("x.word",x.word);s.named("x.nativeParameter",x.nativeParameter);s.named("x.native",x.native);s.named("x.scalar",x.scalar);s.named("x.value",x.value);attributes(s,x.attributeFrame);s.named("x.curve",x.curve);s.named("x.headerRead",x.headerRead);s.named("x.payloadRead",x.payloadRead);s.named("x.timeRead",x.timeRead);s.named("x.shape.interpolatorVtable",x.shape.interpolatorVtable);s.named("x.shape.available",x.shape.available);s.named("x.complete",x.complete);s.named("x.shape.ownerSize",x.shape.ownerSize);s.namedBytes("x.shape.ownerBytes",x.shape.ownerBytes,sizeof(x.shape.ownerBytes));}
}
template<class Sink>static void payload(Sink&s,const EpiFrame&f){
 auto&a=f.content;s.named("a.partId",a.partId);s.named("a.partStart",a.partStart);s.named("a.partDuration",a.partDuration);s.named("a.read.count",a.read.count);s.named("a.read.notes",a.read.notes);s.named("a.read.otherChildren",a.read.otherChildren);
 for(int i=0;i<a.read.count;++i){auto&r=a.read.rows[i];auto&x=a.extra[i];s.named("r.eventId",r.eventId);s.named("reinterpret_cast<uintptr_t>(r.vtableRaw)",reinterpret_cast<uintptr_t>(r.vtableRaw));s.named("r.valuesRead",r.valuesRead);s.named("r.vtableMatchesNoteClass",r.vtableMatchesNoteClass);s.named("r.isController",r.isController);s.named("r.controllerValuesRead",r.controllerValuesRead);s.named("r.pitch",r.pitch);s.named("r.velocity",r.velocity);s.named("r.velocityNormalized",r.velocityNormalized);s.named("r.controller",r.controller);s.named("r.controllerValue",r.controllerValue);s.named("r.controllerNormalized",r.controllerNormalized);s.named("r.start",r.start);s.named("r.duration",r.duration);s.named("x.kind",x.kind);s.named("x.channel",x.channel);s.named("x.typedWord",x.typedWord);s.named("x.typedNorm",x.typedNorm);s.named("x.releaseNorm",x.releaseNorm);s.named("x.releaseByte",x.releaseByte);s.named("x.releaseVelocity",x.releaseVelocity);s.named("static_cast<uint64_t>(x.sysex.size())",static_cast<uint64_t>(x.sysex.size()));if(!x.sysex.empty())s.namedBytes("x.sysex",x.sysex.data(),x.sysex.size());s.named("f.childNativeStart[i]",f.childNativeStart[i]);s.named("f.childNativeLength[i]",f.childNativeLength[i]);}
 s.named("a.curveCount",a.curveCount);for(auto&c:a.curves){s.named("c.eventId",c.eventId);s.named("c.kind",c.kind);if(c.kind==1)s.namedBytes("c.xyw",c.xyw,sizeof(c.xyw));}
}
// Opt-in projection of the frame already captured by the observer/transaction.
// Labels and display values never enter the authoritative SHA byte stream.
static void diagnosticHex(FILE*f,const void*data,size_t count){auto p=static_cast<const unsigned char*>(data);fputc('"',f);for(size_t i=0;i<count;++i)fprintf(f,"%02x",p[i]);fputc('"',f);}
struct DiagnosticFields {
 FILE*f;size_t offset=0,ordinal=0;
 void header(const char*name,const void*p,size_t count){if(ordinal)fputc(',',f);fprintf(f,"{\"ordinal\":%zu,\"offset\":%zu,\"size\":%zu,\"field\":",ordinal,offset,count);jsonString(f,name);fputs(",\"bytes_le_hex\":",f);diagnosticHex(f,p,count);fputs(",\"value\":",f);offset+=count;++ordinal;}
 template<class T>void named(const char*name,const T&v){header(name,&v,sizeof(v));if constexpr(std::is_floating_point<T>::value){if(std::isfinite(v))fprintf(f,"%.17g",static_cast<double>(v));else fputs("null",f);}else if constexpr(std::is_same<T,bool>::value)fputs(v?"true":"false",f);else if constexpr(std::is_signed<T>::value)fprintf(f,"%lld",static_cast<long long>(v));else fprintf(f,"\"%llu\"",static_cast<unsigned long long>(v));fputc('}',f);}
 void namedBytes(const char*name,const void*p,size_t count){header(name,p,count);fputs("null}",f);}
};
static void diagnostics(FILE*f,const EpiFrame&frame){
 if(!frame.musical||!frame.musical->complete){fputs("null",f);return;}auto&o=*frame.musical;
 Hash payloadHash,nestedHash;payload(payloadHash,frame);nested(nestedHash,o.nested);auto ph=payloadHash.finish(),nh=nestedHash.finish();
 fprintf(f,"{\"observation_sha256\":\"%s\",\"context\":{\"sha256\":\"%s\",\"byte_count\":%zu,\"bytes_hex\":",o.digest.c_str(),o.contextDigest.c_str(),o.contextBytes.size());diagnosticHex(f,o.contextBytes.data(),o.contextBytes.size());
 fprintf(f,"},\"payload\":{\"sha256\":\"%s\",\"fields\":[",ph.c_str());DiagnosticFields pf{f};payload(pf,frame);fprintf(f,"],\"byte_count\":%zu}",pf.offset);
 fprintf(f,",\"nested\":{\"sha256\":\"%s\",\"fields\":[",nh.c_str());DiagnosticFields nf{f};nested(nf,o.nested);fprintf(f,"],\"byte_count\":%zu}",nf.offset);
 // Keep exact allocation fields visible in opt-in diagnostics; only nested above enters the semantic SHA.
 Hash rawHash;nested(rawHash,o.nested,false);auto raw=rawHash.finish();
 fprintf(f,",\"nested_raw\":{\"sha256\":\"%s\",\"fields\":[",raw.c_str());DiagnosticFields rf{f};nested(rf,o.nested,false);fprintf(f,"],\"byte_count\":%zu},\"empty_Note_attribute_storage_canonicalized\":true}",rf.offset);
}

static bool metadata(BridgeUnknown*project,uintptr_t part,const unsigned char*h,const EpiFrame&f,MusicalTargetProtection&o,const char**error){
 auto fail=[&](const char*e){*error=e;return false;};
 if(!normalLeftProfile(h)||!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!noteExpressionAttributesBinary(h))return fail("musical_target_native_context_or_NE_profile_required");
 MidiNoteReadArgument selector;selector.hasPartId=true;selector.partId=part;MidiCensusFind find;MidiDynamicFindLease findLease{find};
 if(!midiNoteTimeResolve(project,selector,find))return fail("musical_target_fresh_resolution_failed");
 auto pp=probeMidiTimeContext(find.parentContext,h),cp=probeMidiTimeContext(find.partContext,h);
 if(pp.error||cp.error)return fail("musical_target_parent_child_context_unavailable");
 auto pc=normalLeftPrimary(find.parentContext,h),cc=normalLeftPrimary(find.partContext,h);MidiDynamicRef parentLease(pc),childLease(cc);
 if(!pc||!cc||(uintptr_t)pc!=pp.primary_id||(uintptr_t)cc!=cp.primary_id)return fail("musical_target_retained_context_roles_required");
 auto parent=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)pc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));
 auto child=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));
 if(!parent.legacy.available||!parent.origin.observed||!child.legacy.available||!child.origin.observed)return fail("musical_target_descriptors_or_origins_unavailable");
 using Get=double(*)(void*,void*);double end=((Get)(h+0x31882c0))(pc,(void*)(part-0x20)),origin=((Get)(h+0x3188610))(pc,(void*)(part-0x20));
 if(!std::isfinite(end)||!std::isfinite(origin))return fail("musical_target_Part_geometry_nonfinite");
 o.pid=GetCurrentProcessId();o.root=(uintptr_t)project;o.part=part;o.path.assign(find.indexPath,find.indexPath+find.indexPathLength);
 Bytes encoded;const char tag[]="Cubase-musical-target-context-v1";encoded.add(tag,sizeof(tag));encoded.field(o.pid);encoded.field(o.root);encoded.field(o.part);encoded.field(static_cast<uint64_t>(o.path.size()));for(int i:o.path)encoded.field(i);
 context(encoded,parent);context(encoded,child);encoded.add(f.partRaw,sizeof(f.partRaw));encoded.field(end);encoded.field(origin);encoded.field(f.content.partStart);encoded.field(f.content.partDuration);
 encoded.field(static_cast<uint64_t>(f.topology.size()));std::vector<uintptr_t>dataTokens;
 for(auto&r:f.topology){encoded.field(r.id);encoded.field(r.parent);encoded.field(r.vtable);encoded.field(r.index);
  if(r.vtable!=(uintptr_t)h+0x5f3fd10)continue;
  uintptr_t primary=r.id-0x20,pvt=0,method=0,data=0,dataVT=0;static constexpr const auto& leaf = ::compat_pins::tokens.k253;unsigned char bytes[5]{};
  if(r.id<0x20||!nativeWindowContextRead(primary,&pvt,8)||pvt!=(uintptr_t)h+0x5f3f960||!nativeWindowContextRead(pvt+0x230,&method,8)||method!=(uintptr_t)h+0x1bc0400||!nativeWindowContextRead((uintptr_t)h+0x31baef0,bytes,5)|| compat_pins::compare(bytes,leaf,5)||!nativeWindowContextRead(primary+0x58,&data,8)||!data||!nativeWindowContextRead(data,&dataVT,8))return fail("musical_target_formal_Part_data_unreadable");
  double start=0,length=0,offset=0;if(!normalLeftRawFields((BridgeUnknown*)r.id,start,length,offset))return fail("musical_target_Part_metadata_unreadable");
  encoded.field(data);encoded.field(dataVT);encoded.field(start);encoded.field(length);encoded.field(offset);dataTokens.push_back(data);if(r.id==part)o.sharedData=data;
 }
 if(!o.sharedData)return fail("musical_target_missing_formal_shared_data");for(auto data:dataTokens)o.aliases+=data==o.sharedData;
 o.contextBytes=std::move(encoded.value);Hash contextHash;contextHash.add(o.contextBytes.data(),o.contextBytes.size());o.contextDigest=contextHash.finish();if(o.contextDigest.empty())return fail("musical_target_context_SHA256_failed");
 o.nested=note_expression_census::captureNestedForRows(find,h,f.content.read);if(!o.nested.complete)return fail(o.nested.error?o.nested.error:"musical_target_NE_incomplete");
 Hash full;const char fullTag[]="Cubase-musical-target-observation-v1";full.add(fullTag,sizeof(fullTag));full.field(static_cast<uint64_t>(o.contextBytes.size()));full.add(o.contextBytes.data(),o.contextBytes.size());payload(full,f);nested(full,o.nested);o.digest=full.finish();
 if(o.digest.empty())return fail("musical_target_observation_SHA256_failed");o.complete=true;return true;
}
static void emit(FILE*f,const EpiFrame&frame){
 if(!frame.musical||!frame.musical->complete){fputs("null",f);return;}auto&o=*frame.musical;int ccCount=0;for(auto&x:frame.content.extra)ccCount+=x.kind==MidiUnifiedCC;
 fprintf(f,"{\"schema\":\"musical_insert_target_v1\",\"expected_pid\":%u,\"expected_root\":\"%llx\",\"part_id\":\"%llx\",\"part_path\":[",o.pid,(unsigned long long)o.root,(unsigned long long)o.part);
 for(size_t i=0;i<o.path.size();++i)fprintf(f,"%s%d",i?",":"",o.path[i]);
 fprintf(f,"],\"observation_sha256\":\"%s\",\"context_sha256\":\"%s\",\"event_count\":%d,\"note_count\":%d,\"cc_count\":%d,\"NE_complete\":true,\"shared_data_token\":\"%llx\",\"shared_alias_count\":%u}",o.digest.c_str(),o.contextDigest.c_str(),frame.content.read.count,frame.content.read.notes,ccCount,(unsigned long long)o.sharedData,o.aliases);
}
}
static void emitEpiMusicalDiagnostics(FILE*f,const EpiFrame&frame){musical_target_observation::diagnostics(f,frame);}
static bool epiCaptureMusical(BridgeUnknown*p,uintptr_t part,const unsigned char*h,EpiFrame&frame,const char**error){
 auto data=std::make_shared<MusicalTargetProtection>();if(!musical_target_observation::metadata(p,part,h,frame,*data,error))return false;frame.musical=std::move(data);return true;
}
static bool epiMusicalSame(const EpiFrame&a,const EpiFrame&b){
 if(!a.musical&&!b.musical)return true;if(!a.musical||!b.musical)return false;
 return a.musical->complete&&b.musical->complete&&a.musical->contextBytes==b.musical->contextBytes&&note_expression_census::sameNested(a.musical->nested,b.musical->nested,true);
}
static bool epiExpectedMusicalObservation(const EpiFrame&a,const char*digest){return a.musical&&a.musical->complete&&a.musical->digest==digest;}
static bool epiMusicalDelta(const EpiFrame&a,const EpiFrame&b,const uintptr_t*ids,int count){
 if(!a.musical&&!b.musical)return true;if(!a.musical||!b.musical||!a.musical->complete||!b.musical->complete||a.musical->contextBytes!=b.musical->contextBytes)return false;
 auto&before=a.musical->nested;auto&after=b.musical->nested;
 size_t expectedNotes=0;
 for(int i=0;i<count;++i){
  const auto*row=midiNoteTimeRow(b.content.read,ids[i]);
  if(!row)return false;
  expectedNotes+=row->vtableMatchesNoteClass;
 }
 if(after.notes.size()!=before.notes.size()+expectedNotes||after.points.size()!=before.points.size())return false;
 note_expression_census::NestedFrame oldAfter;oldAfter.complete=after.complete;oldAfter.points=after.points;int added=0;
 for(auto&note:after.notes){if(midiNoteTimeRow(a.content.read,note.id)){oldAfter.notes.push_back(note);continue;}
  bool expected=false;for(int i=0;i<count;++i)expected|=ids[i]==note.id;
  if(!expected||!note.complete||note.count!=0||!note_expression_census::confirmedEmptyAttributes(note.attributeFrame))return false;++added;
 }
 return (size_t)added==expectedNotes&&note_expression_census::sameNested(before,oldAfter,true);
}
static void emitEpiMusicalProof(FILE*f,const EpiFrame&before,const EpiFrame&after,const uintptr_t*ids,int count,bool verified){
 fputs(",\"musical_observation\":",f);if(!verified||!before.musical||!after.musical){fputs("null",f);return;}
 fputs("{\"version\":1,\"before\":",f);musical_target_observation::emit(f,before);fputs(",\"after\":",f);musical_target_observation::emit(f,after);
 fputs(",\"old_payload_preserved\":true,\"old_NE_preserved\":true,\"new_Note_NE_empty\":true,\"events\":[",f);
 for(int i=0;i<count;++i){int index=midiDynamicIndex(after.content.read,ids[i]);if(i)fputc(',',f);if(index<0){fputs("null",f);continue;}auto&r=after.content.read.rows[index];auto&x=after.content.extra[index];
  fprintf(f,"{\"event_id\":\"%llx\",\"pitch\":%d,\"velocity\":%d,\"channel\":%d,\"start_scalar\":%.17g,\"duration_scalar\":%.17g,\"stored_start_native\":%.17g,\"stored_length_native\":%.17g}",(unsigned long long)r.eventId,r.pitch,r.velocity,x.channel,r.start,r.duration,after.childNativeStart[index],after.childNativeLength[index]);
 }fputs("]}",f);
}
static void inspectMusicalInsertTarget(FILE*f,const char*argument)try{
 std::string diagnosticPlain;bool diagnostics=epiDiagnosticArgument(argument,diagnosticPlain,false);if(diagnostics)argument=diagnosticPlain.c_str();
 unsigned pid=0;unsigned long long root=0,part=0;char path[128]{};int used=0;
 if(!argument||sscanf_s(argument,"expected_pid=%u:expected_root=%llx:part_path=%127[^:]:part_id=%llx%n",&pid,&root,path,(unsigned)sizeof(path),&part,&used)!=4||!used||argument[used]||pid!=GetCurrentProcessId()||!root||!part){controlError(f,"explicit_current_PID_root_Part_path_identity_required");return;}
 char selectorText[192]{};snprintf(selectorText,sizeof(selectorText),"part_path=%s:part_id=%llx",path,part);MidiNoteReadArgument selector;
 if(!midiNoteReadArgument(selectorText,&selector)){controlError(f,"canonical_musical_target_selector_required");return;}
 auto project=currentProjectOwned();MidiDynamicRef projectLease(project);if(!project||(uintptr_t)project!=root){controlError(f,"expected_active_root_mismatch");return;}
 MidiCensusFind find;MidiDynamicFindLease findLease{find};if(!midiNoteTimeResolve(project,selector,find)||(uintptr_t)find.event!=part){controlError(f,"fresh_musical_target_path_identity_mismatch");return;}
 const char*error=nullptr;auto history=checkedProjectHistory(project,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 if(!history||!epiHistoryProfile(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){controlError(f,error?error:"musical_target_idle_verified_history_required");return;}
 auto top=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);auto h=(const unsigned char*)GetModuleHandleW(nullptr);EpiFrame a,b;
 bool first=epiCapture(project,(uintptr_t)part,h,a,&error,true),second=first&&epiCapture(project,(uintptr_t)part,h,b,&error,true);
 auto active=currentProjectOwned();MidiDynamicRef activeLease(active);bool rootSame=active&&active==project;
 bool hist=rootSame&&checkedProjectHistory(project,&error)==history&&bridge_edit::top<Entry>(history)==top&&bridge_edit::redo<Entry>(history)==redo&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 bool stable=first&&second&&epiFrameEqual(a,b);auto pending=collectNativeActivationPending();bool ok=stable&&hist&&!pending.overflow;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"observation_version\":1,\"complete_dynamic_target\":%s,\"two_snapshots_stable\":%s,\"active_root_unchanged\":%s,\"history_unchanged\":%s,\"pending_receipt_count\":%u,\"pending_inventory_overflow\":%s,\"observation\":",ok?"true":"false",first&&second?"true":"false",stable?"true":"false",rootSame?"true":"false",hist?"true":"false",pending.count,pending.overflow?"true":"false");
 if(ok)musical_target_observation::emit(f,b);else fputs("null",f);fputs(",\"pending_receipts\":",f);emitNativeActivationPending(f,pending);emitNativeOrdinaryEditDisposition(f);if(diagnostics)emitEpiDiagnosticPair(f,"observer_first_second",a,b);fputs(",\"error\":",f);jsonString(f,ok?nullptr:error?error:!hist?"musical_target_root_or_history_changed":!stable?"musical_target_changed_during_observation":"pending_inventory_incomplete");fputc('}',f);
}catch(const std::bad_alloc&){controlError(f,"musical_target_allocation_failed");}
 catch(const std::length_error&){controlError(f,"musical_target_size_unrepresentable");}
