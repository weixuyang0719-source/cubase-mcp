#pragma once
// Independent official controller private-state role; no processor bytes passed as controller state.
struct StripControllerOwnState{Result result=-1;bool complete=false;std::vector<unsigned char>bytes;};
static StripControllerOwnState stripControllerOwnCapture(BridgeUnknown*ctrl){StripControllerOwnState r;auto s=captureStripSdkState(nullptr,ctrl,false,true);r.result=s.controllerResult;r.complete=s.controllerComplete;r.bytes=std::move(s.controller);return r;}
static bool stripControllerOwnEqual(const StripControllerOwnState&a,const StripControllerOwnState&b){return a.result==b.result&&a.complete==b.complete&&(!a.complete||a.bytes==b.bytes);}
struct StripControllerOwnRestore{bool attempted=false,accepted=false;Result result=-1;bool streamComplete=false;};
static StripControllerOwnRestore stripControllerOwnApply(BridgeUnknown*ctrl,const StripControllerOwnState&before){StripControllerOwnRestore r;if(!ctrl||!before.complete)return r;auto*stream=new StripStateStream;stream->bytes=before.bytes;stream->writable=false;r.attempted=true;r.result=slot<Result(*)(void*,void*)>(ctrl,6)(ctrl,stream);r.streamComplete=!stream->failed&&stream->refs==1;r.accepted=r.result==OK&&r.streamComplete;stream->release();return r;}

// After standard receipt, processing capture, native apply and nonempty receipt helpers.
// No CID selection/unload/reload. All calls run under the existing verified GUI/profile gate.
struct StripSameStateReceipt {
 bool valid=false,sealed=false,submitted=false; unsigned long long token=0;
 StripStandardSelector selector; StripStandardTarget held; BridgeUnknown*componentIdentity=nullptr;
 StripModuleFlatState before,after; std::vector<unsigned char>blob,afterBlob;
 StripControllerOwnState controllerBefore,controllerAfter; std::wstring controllerArchive;
 StripBinaryIdentity hash,afterHash; NativePluginUID cid={}; std::wstring archive;
};
static StripSameStateReceipt stripSameState;
struct StripBaselineRollbackPlan{bool valid=false;unsigned long long token=0,receipt=0,created=0;unsigned long pid=0;StripModuleFlatState all;std::vector<unsigned char>blob;StripControllerOwnState own;StripBinaryIdentity hash;};
static std::unique_ptr<StripBaselineRollbackPlan>stripBaselineRollbackPlan,stripGroupKeepPlan;
static bool stripBaselineRollbackApplying=false;
static void clearStripBaselineRollbackPlan(){stripBaselineRollbackPlan.reset();stripGroupKeepPlan.reset();}

static void clearStripSameState(){clearStripBaselineRollbackPlan();if(stripSameState.componentIdentity)stripSameState.componentIdentity->release();stripStandardRelease(stripSameState.held);stripSameState=StripSameStateReceipt{};}
static BridgeUnknown* stripSameComponentIdentity(BridgeUnknown*node,bool serializeState=true){
 auto probe=stripCaptureProcessingComponent(node,serializeState);if(!probe.layoutVerified||!(serializeState?probe.blob.componentComplete:probe.componentPresent))return nullptr;
 BridgeUnknown*access=nullptr,*component=nullptr,*identity=nullptr;
 if(node->query(controllerAccessIID,(void**)&access)!=OK||!access)return nullptr;
 uintptr_t wrapper=0,borrowed=0;
 if(stripOwnerRead((uintptr_t)access+0xc8,&wrapper,8)&&wrapper&&stripOwnerRead(wrapper+0x28,&borrowed,8)&&borrowed&&((BridgeUnknown*)borrowed)->query(stripComponentIID,(void**)&component)==OK&&component)identity=pluginStandardIdentity(component);
 if(component)component->release();access->release();return identity;
}
static bool stripSameCID(void*channels,const StripStandardSelector&s,NativePluginUID&cid,const char**error){
 void*channel=nullptr,*module=nullptr;BridgeUnknown*p=nullptr,*service=nullptr;bool ok=false;
 if(STRIP_RECEIPT_PARENT(channels,s,&channel,&module,error)&&(p=STRIP_MODULE_PARAMETER(module,"effectType"))&&STRIP_MODULE_SUPPORTED(p)&&(service=STRIP_MODULE_SERVICE()))ok=STRIP_MODULE_GET(service,p,&cid)==OK&&!pluginUIDZero(cid);
 if(service)service->release();if(p)p->release();return ok;
}
static bool stripSameIdentity(void*channels,bool serializeState=true){auto&r=stripSameState;
 if(!r.valid||!STRIP_RECEIPT_SAME(channels,r.selector,r.held))return false;
 auto*component=stripSameComponentIdentity((BridgeUnknown*)r.held.node,serializeState);bool same=component&&component==r.componentIdentity;if(component)component->release();
 NativePluginUID cid={};return same&&stripSameCID(channels,r.selector,cid,nullptr)&&pluginUIDEqual(cid,r.cid);
}
static void stripSameHashText(const StripBinaryIdentity&hash,char*out){for(int i=0;i<32;++i)sprintf_s(out+2*i,65-2*i,"%02x",hash.digest[i]);}
static bool stripSameOwnedEdit(){auto&r=stripSameState;auto&e=stripStandardReceipt;
 if(!e.valid||(e.recoveryOnly&&!e.groupOwned)||!e.ownerLease.get()||e.project!=(uintptr_t)r.held.project||e.node!=(uintptr_t)r.held.nodeIdentity||e.controller!=(uintptr_t)r.held.controllerIdentity||e.selector.epoch!=r.selector.epoch||e.selector.serial!=r.selector.serial||e.selector.slot!=r.selector.slot||e.selector.child!=r.selector.child)return false;
 for(auto&row:r.before.rows)if(row.slot==r.selector.slot&&row.child==r.selector.child)return row.values&&stripStandardEqual(*row.values,e.before);
 return false;
}
// IComponent serialization need not contain every controller parameter. Complete
// only observed missing values, after state apply, through the already verified
// controller-only official setter; processor bytes must remain original. Never re-quantize a matched value.
struct StripSameCompletionWrite{uint32_t id=0;double before=0,wanted=0;StripStandardEditResult gesture;};
struct StripSameCompletionResult{bool attempted=false,complete=false;std::vector<StripSameCompletionWrite>writes;};
static bool stripSameCompleteControlled(void*channels,unsigned long long request,StripSameCompletionResult&out,const char**error){
 auto&r=stripSameState;const StripStandardSnapshot*original=nullptr;
 for(auto&row:r.before.rows)if(row.slot==r.selector.slot&&row.child==r.selector.child)original=row.values.get();
 auto fail=[&](const char*message){if(error&&!*error)*error=message;return false;};
 if(!original||!original->complete||!stripSameIdentity(channels))return fail("strip_state_completion_original_or_identity_unavailable");
 StripStandardSnapshot current;
 if(!STRIP_RECEIPT_SNAPSHOT(r.held.controller,current,error)||!current.complete||current.count!=original->count)return fail("strip_state_completion_snapshot_unavailable");
 // Validate the whole repair plan before the first additional write. Flag0 is
 // non-automatable, not read-only. Do not widen the public parameter edit policy.
 for(int i=0;i<original->count;++i){const auto&x=original->rows[i];auto*y=stripStandardRow(current,x.info.id);
  if(!y||!stripStandardInfoEqual(x.info,y->info))return fail("strip_state_completion_metadata_changed");
  if(x.value==y->value)continue;int policy=stripStandardPolicy(x.info);if(policy==1||policy==2)continue;
  if(policy!=0&&x.info.flags!=0)return fail("strip_state_completion_parameter_not_editable");
  StripSameCompletionWrite write;write.id=x.info.id;write.before=y->value;write.wanted=x.value;out.writes.push_back(write);
 }
 if(out.writes.empty()){out.complete=stripStandardEqual(*original,current);return out.complete;}
 StripStandardTarget target;
 if(!STRIP_RECEIPT_ACQUIRE(channels,r.selector,target,true,error))return false;
 auto cleanup=[&](){stripStandardRelease(target);};
 if(target.project!=r.held.project||target.channel!=r.held.channel||target.nodeIdentity!=r.held.nodeIdentity||target.controllerIdentity!=r.held.controllerIdentity){cleanup();return fail("strip_state_completion_handler_owner_changed");}
 StripStandardSnapshot queued;
 if(!STRIP_RECEIPT_SAME(channels,r.selector,target)||!STRIP_RECEIPT_SNAPSHOT(target.controller,queued,error)||!stripStandardEqual(current,queued)){cleanup();return fail("strip_state_completion_changed_before_write");}
 out.attempted=true;
 for(auto&write:out.writes){
  if(!stripSameIdentity(channels)||!STRIP_RECEIPT_SAME(channels,r.selector,target)){cleanup();return fail("strip_state_completion_identity_changed");}
  if(!STRIP_STANDARD_JOURNAL(request,"same_instance_completion_before",r.selector,current,write.id,write.wanted,nullptr)){cleanup();return fail("strip_state_completion_before_journal_failed");}
  std::vector<unsigned char>processorBefore;if(!STRIP_BINARY_CAPTURE(channels,r.selector,processorBefore,error)||processorBefore!=r.blob){cleanup();return fail("strip_controller_completion_requires_original_processor_bytes_before_any_set");}
  auto&g=write.gesture;g.set=slot<Result(*)(void*,uint32_t,double)>(target.controller,15)(target.controller,write.id,write.wanted);g.accepted=slot<double(*)(void*,uint32_t)>(target.controller,14)(target.controller,write.id);g.after=g.accepted;g.controllerVerified=g.set==OK&&g.after==write.wanted;
  if(!g.controllerVerified){cleanup();return fail("strip_controller_only_exact_set_unverified");}
  std::vector<unsigned char>processorAfter;if(!STRIP_BINARY_CAPTURE(channels,r.selector,processorAfter,error)||processorAfter!=r.blob){cleanup();return fail("strip_controller_only_set_changed_original_processor_bytes");}
  for(int i=0;i<current.count;++i)if(current.rows[i].info.id==write.id)current.rows[i].value=write.wanted;
  // Detect unplanned coupling after every write; never silently repair a new
  // side-effect or replay a failed parameter/serialized state request.
  if(!STRIP_RECEIPT_SNAPSHOT(target.controller,queued,error)||!stripStandardEqual(current,queued)||!STRIP_RECEIPT_SAME(channels,r.selector,target)){cleanup();return fail("strip_state_completion_non_target_changed");}
  if(!STRIP_STANDARD_JOURNAL(request,"same_instance_completion_after",r.selector,queued,write.id,write.wanted,nullptr)){cleanup();return fail("strip_state_completion_after_journal_failed");}
 }
 out.complete=stripStandardEqual(*original,queued)&&stripSameIdentity(channels);cleanup();
 if(!out.complete)return fail("strip_state_completion_full_controlled_frame_unverified");return true;
}
static bool stripArchiveControllerOwnState(unsigned long long request,const StripStandardSelector&s,const std::vector<unsigned char>&bytes,const StripBinaryIdentity&identity,std::wstring&path){if(!identity.valid||bytes.size()>16*1024*1024)return false;auto checked=stripBinaryIdentity(bytes);if(!checked.valid|| compat_pins::compare(checked.digest,identity.digest,32))return false;wchar_t name[160],digest[65];for(int i=0;i<32;++i)swprintf_s(digest+i*2,65-i*2,L"%02x",identity.digest[i]);swprintf_s(name,L"strip-controller-state-%llu-%llx-%u-%d-%ls.bin",request,s.epoch,s.serial,s.slot,digest);path=bridgeDir;path+=name;HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr);if(file==INVALID_HANDLE_VALUE)return false;DWORD written=0;bool ok=WriteFile(file,bytes.data(),(DWORD)bytes.size(),&written,nullptr)&&written==bytes.size()&&FlushFileBuffers(file);CloseHandle(file);if(!ok)return false;file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(file==INVALID_HANDLE_VALUE)return false;LARGE_INTEGER size{};std::vector<unsigned char>roundtrip(bytes.size());DWORD count=0;ok=GetFileSizeEx(file,&size)&&size.QuadPart==(LONGLONG)bytes.size()&&(bytes.empty()||(ReadFile(file,roundtrip.data(),(DWORD)roundtrip.size(),&count,nullptr)&&count==bytes.size()));CloseHandle(file);if(!ok)return false;auto observed=stripBinaryIdentity(roundtrip);return observed.valid&&! compat_pins::compare(observed.digest,identity.digest,32);}
static bool stripSameCapture(void*channels,const StripStandardSelector&s,unsigned long long token,const char**error){
 if(stripSameState.valid||stripStandardReceipt.valid||stripNonemptyStateReceipt.valid){*error="strip_state_pending_receipt";return false;}
 if(s.child!=0){*error="strip_state_single_child_required";return false;}
 StripStandardTarget held;StripMenuOwnerState before,second;std::vector<unsigned char>blob,check;BridgeUnknown*component=nullptr;NativePluginUID cid={};std::wstring archive,ownArchive;StripControllerOwnState ownBefore,ownCheck;
 auto cleanup=[&](){if(component)component->release();stripStandardRelease(held);releaseStripMenuOwner(before);releaseStripMenuOwner(second);};
 bool ok=STRIP_RECEIPT_ACQUIRE(channels,s,held,false,error)&&STRIP_RECEIPT_CAPTURE(channels,s,before,error)&&stripModuleChildShape(before,s.slot,1,true)&&stripSameCID(channels,s,cid,error)&&STRIP_BINARY_CAPTURE(channels,s,blob,error)&&!blob.empty()&&STRIP_BINARY_CAPTURE(channels,s,check,error)&&blob==check&&(component=stripSameComponentIdentity((BridgeUnknown*)held.node))&&STRIP_RECEIPT_CAPTURE(channels,s,second,error)&&stripMenuOwnerEqual(before,second)&&STRIP_RECEIPT_SAME(channels,s,held);
 if(ok){ownBefore=stripControllerOwnCapture(held.controller);ownCheck=stripControllerOwnCapture(held.controller);}ok=ok&&stripControllerOwnEqual(ownBefore,ownCheck)&&!(ownBefore.result==OK&&!ownBefore.complete);
 if(ok&&ownBefore.complete){auto ownHash=stripBinaryIdentity(ownBefore.bytes);if(!stripArchiveControllerOwnState(token,s,ownBefore.bytes,ownHash,ownArchive))ownArchive.clear();}
 auto hash=stripBinaryIdentity(blob);/* build 41: archive/journal best effort, never a precondition (owner: Cubase's undo is the safety net) */if(ok&&!(STRIP_BINARY_ARCHIVE(token,s,blob,hash,archive)&&STRIP_MODULE_LOAD_JOURNAL(token,"same_instance_capture",s,before,cid)))archive.clear();
 if(ok)ok=STRIP_BINARY_CAPTURE(channels,s,check,error)&&blob==check&&STRIP_RECEIPT_CAPTURE(channels,s,second,error)&&stripMenuOwnerEqual(before,second)&&STRIP_RECEIPT_SAME(channels,s,held);
 if(ok){auto*finalComponent=stripSameComponentIdentity((BridgeUnknown*)held.node);NativePluginUID finalCID={};ok=finalComponent&&component==finalComponent&&stripSameCID(channels,s,finalCID,error)&&pluginUIDEqual(cid,finalCID);if(finalComponent)finalComponent->release();}
 if(ok){auto finalOwn=stripControllerOwnCapture(held.controller);ok=stripControllerOwnEqual(ownBefore,finalOwn);}
 if(ok){auto&r=stripSameState;r.valid=true;r.token=token;r.selector=s;r.held=held;held=StripStandardTarget{};r.componentIdentity=component;component=nullptr;r.before=stripModuleFlatten(before);r.blob=std::move(blob);r.hash=hash;r.cid=cid;r.archive=std::move(archive);r.controllerBefore=std::move(ownBefore);r.controllerArchive=std::move(ownArchive);}
 else if(!*error)*error="strip_state_capture_unstable_or_archive_failed";cleanup();return ok;
}
static bool stripSameSeal(void*channels,const char**error){
 auto&r=stripSameState;if(r.sealed&&stripStandardReceipt.groupOwned){*error="strip_group_after_already_sealed_no_rebind";return false;}if(r.submitted){*error="strip_state_restore_already_submitted_no_replay";return false;}
 if(!stripSameIdentity(channels)||!stripSameOwnedEdit()){*error="strip_state_same_instance_owned_edit_required";return false;}
 StripMenuOwnerState current,second;std::vector<unsigned char>blob,check;
 bool ok=STRIP_RECEIPT_CAPTURE(channels,r.selector,current,error)&&stripModuleFlatEqual(r.before,current,r.selector.slot)&&STRIP_BINARY_CAPTURE(channels,r.selector,blob,error)&&!blob.empty()&&STRIP_BINARY_CAPTURE(channels,r.selector,check,error)&&blob==check&&STRIP_RECEIPT_CAPTURE(channels,r.selector,second,error)&&stripMenuOwnerEqual(current,second)&&stripSameIdentity(channels);
 bool target=false;for(auto&row:current.rows)if(row.slot==r.selector.slot&&row.child==r.selector.child)target=row.identity==r.held.nodeIdentity&&row.controllerIdentity==r.held.controllerIdentity&&row.values&&stripStandardEqual(*row.values,stripStandardReceipt.after);
 ok=ok&&target;if(ok){auto own1=stripControllerOwnCapture(r.held.controller),own2=stripControllerOwnCapture(r.held.controller);ok=stripControllerOwnEqual(own1,own2)&&own1.complete==r.controllerBefore.complete&&own1.result==r.controllerBefore.result;if(ok)r.controllerAfter=std::move(own1);}
 if(ok){r.after=stripModuleFlatten(current);r.afterBlob=std::move(blob);r.afterHash=stripBinaryIdentity(r.afterBlob);r.sealed=r.afterHash.valid;ok=r.sealed;}
 if(!ok&&!*error)*error="strip_state_post_edit_unstable";releaseStripMenuOwner(current);releaseStripMenuOwner(second);return ok;
}

struct StripStateByteDifference{size_t offset=0;bool expectedPresent=false,currentPresent=false;unsigned char expected=0,current=0;};
struct StripStateDifference{bool equal=false;size_t differing=0;std::vector<StripStateByteDifference>first;};
static StripStateDifference stripStateDifference(const std::vector<unsigned char>&a,const std::vector<unsigned char>&b){StripStateDifference out;out.equal=a==b;size_t count=a.size()>b.size()?a.size():b.size();for(size_t i=0;i<count;++i){bool x=i<a.size(),y=i<b.size();if(x&&y&&a[i]==b[i])continue;++out.differing;if(out.first.size()<32)out.first.push_back({i,x,y,x?a[i]:(unsigned char)0,y?b[i]:(unsigned char)0});}return out;}
static void stripEmitStateDifference(FILE*f,const std::vector<unsigned char>&a,const std::vector<unsigned char>&b){auto d=stripStateDifference(a,b);auto x=stripBinaryIdentity(a),y=stripBinaryIdentity(b);char xs[65]{},ys[65]{};stripSameHashText(x,xs);stripSameHashText(y,ys);fprintf(f,"{\"expected_bytes\":%zu,\"current_bytes\":%zu,\"expected_sha256_valid\":%s,\"current_sha256_valid\":%s,\"expected_sha256\":\"%s\",\"current_sha256\":\"%s\",\"exact_equal\":%s,\"differing_offset_count\":%zu,\"reported_offset_limit\":32,\"first_differences\":[",a.size(),b.size(),x.valid?"true":"false",y.valid?"true":"false",xs,ys,d.equal?"true":"false",d.differing);for(size_t i=0;i<d.first.size();++i){auto&v=d.first[i];if(i)fputc(',',f);fprintf(f,"{\"offset\":%zu,\"expected_byte\":",v.offset);if(v.expectedPresent)fprintf(f,"%u",(unsigned)v.expected);else fputs("null",f);fputs(",\"current_byte\":",f);if(v.currentPresent)fprintf(f,"%u",(unsigned)v.current);else fputs("null",f);fputc('}',f);}fputs("]}",f);}
static void stripSameStateDifferenceOperation(FILE*f,void*channels,const char*tail){
 unsigned long long token=0;int consumed=0;auto&r=stripSameState;
 if(!tail||sscanf_s(tail,"%llu%n",&token,&consumed)!=1||!consumed||tail[consumed]||!token||!r.valid||r.token!=token||!r.sealed||r.blob.size()>16*1024*1024){controlError(f,"retained_sealed_same_instance_receipt_required_read_only");return;}
 // Existing formal controller-access layout, official IComponent QI and retained
 // instance/CID checks. Identity checks do NOT invoke hidden getState calls.
 const bool submittedAtEntry=r.submitted;auto original=r.blob;auto sealed=r.afterBlob;auto hash=stripBinaryIdentity(original);if(!hash.valid||!r.hash.valid|| compat_pins::compare(hash.digest,r.hash.digest,32)||!stripSameIdentity(channels,false)){controlError(f,"owned_state_original_integrity_or_exact_instance_changed_no_capture");return;}
 auto first=stripCaptureProcessingComponent((BridgeUnknown*)r.held.node);
 bool middle=stripSameIdentity(channels,false);
 StripProcessingComponentCapture second;if(middle)second=stripCaptureProcessingComponent((BridgeUnknown*)r.held.node);
 bool final=middle&&stripSameIdentity(channels,false)&&r.valid&&r.sealed&&r.submitted==submittedAtEntry&&r.token==token&&r.blob==original&&r.afterBlob==sealed;
 auto frame1=std::make_unique<StripMenuOwnerState>(),frame2=std::make_unique<StripMenuOwnerState>();const char*frameError=nullptr;
 bool frameRead1=final&&STRIP_RECEIPT_CAPTURE(channels,r.selector,*frame1,&frameError);
 bool frameRead2=frameRead1&&STRIP_RECEIPT_CAPTURE(channels,r.selector,*frame2,&frameError);
 bool frameStable=frameRead2&&stripMenuOwnerEqual(*frame1,*frame2);
 bool sealedFrame1=frameRead1&&stripModuleFlatEqual(r.after,*frame1),sealedFrame2=frameRead2&&stripModuleFlatEqual(r.after,*frame2);
 auto own1=stripControllerOwnCapture(r.held.controller),own2=stripControllerOwnCapture(r.held.controller);
 bool ownStable=stripControllerOwnEqual(own1,own2),ownSealed=stripControllerOwnEqual(own1,r.controllerAfter);
 final=final&&stripSameIdentity(channels,false)&&r.valid&&r.token==token&&r.submitted==submittedAtEntry&&r.blob==original&&r.afterBlob==sealed;
 bool componentComplete=first.layoutVerified&&first.componentPresent&&first.blob.componentComplete&&second.layoutVerified&&second.componentPresent&&second.blob.componentComplete&&final;
 bool frameComplete=frameRead1&&frameRead2;bool privateComplete=own1.result==r.controllerAfter.result&&own2.result==r.controllerAfter.result&&own1.complete==r.controllerAfter.complete&&own2.complete==r.controllerAfter.complete;bool complete=componentComplete&&frameComplete&&privateComplete;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"receipt\":\"%llu\",\"retained_failed_restore_only\":false,\"owner_identity_guard_preserved\":%s,\"original_in_memory_bytes_integrity_verified\":true,\"archive_file_integrity_checked\":false,\"current_read1_complete\":%s,\"current_read2_complete\":%s,\"current_read1_getState_result\":%d,\"current_read2_getState_result\":%d,\"official_interface\":\"IComponent.getState via existing verified owner/QI/IBStream\",\"getState_current_read_attempts\":%u,\"identity_checks_serialize_state\":false,\"component_setState_called\":false,\"controller_setState_called\":false,\"parameter_or_gesture_write_called\":false,\"notification_called\":false,\"module_unload_or_reload_called\":false,\"retained_receipt_released_or_cleared\":false,\"temporary_interface_refs_balanced\":true,\"restore_replay_allowed\":false,\"receipt_retained\":true,\"binary_difference_not_parameter_interpretation\":true,\"original_vs_current_read1\":",complete?"true":"false",token,final?"true":"false",first.blob.componentComplete?"true":"false",second.blob.componentComplete?"true":"false",first.blob.componentResult,second.blob.componentResult,middle?2u:1u);
 if(first.blob.componentComplete)stripEmitStateDifference(f,original,first.blob.component);else fputs("null",f);
 fputs(",\"original_vs_current_read2\":",f);if(second.blob.componentComplete)stripEmitStateDifference(f,original,second.blob.component);else fputs("null",f);
 fputs(",\"current_read1_vs_read2\":",f);if(first.blob.componentComplete&&second.blob.componentComplete)stripEmitStateDifference(f,first.blob.component,second.blob.component);else fputs("null",f);
 fprintf(f,",\"restore_submitted_at_entry\":%s,\"sealed_full_frame_read1_complete\":%s,\"sealed_full_frame_read2_complete\":%s,\"sealed_full_frame_read1_exact\":%s,\"sealed_full_frame_read2_exact\":%s,\"full_frame_double_stable\":%s,\"controller_private_double_stable\":%s,\"controller_private_matches_sealed\":%s,\"sealed_vs_current_read1\":",submittedAtEntry?"true":"false",frameRead1?"true":"false",frameRead2?"true":"false",sealedFrame1?"true":"false",sealedFrame2?"true":"false",frameStable?"true":"false",ownStable?"true":"false",ownSealed?"true":"false");
 if(first.blob.componentComplete)stripEmitStateDifference(f,sealed,first.blob.component);else fputs("null",f);
 fputs(",\"sealed_vs_current_read2\":",f);if(second.blob.componentComplete)stripEmitStateDifference(f,sealed,second.blob.component);else fputs("null",f);
 fprintf(f,",\"component_diagnostic_complete\":%s,\"frame_diagnostic_complete\":%s,\"private_status_diagnostic_complete\":%s,\"controller_private_supported\":%s,\"frame_error\":",componentComplete?"true":"false",frameComplete?"true":"false",privateComplete?"true":"false",own1.complete?"true":"false");jsonString(f,frameError);
 releaseStripMenuOwner(*frame1);releaseStripMenuOwner(*frame2);
 fputs(",\"error\":",f);jsonString(f,complete?nullptr:"owned_current_state_read_or_instance_stability_unverified");fputc('}',f);
}
// Explicitly discard only a module originally loaded into an owned empty slot.
// This deliberately does not claim to restore the edited component's state.
static bool stripDiscardFlatEqual(const StripModuleFlatState&a,const StripModuleFlatState&b){
 if(!a.complete||!b.complete||a.project!=b.project||a.channel!=b.channel||a.rows.size()!=b.rows.size())return false;
 for(auto&x:a.rows){const StripModuleFlatRow*y=nullptr;for(auto&z:b.rows)if(z.slot==x.slot&&z.child==x.child)y=&z;if(!y||x.identity!=y->identity||x.controller!=y->controller||bool(x.values)!=bool(y->values)||(x.values&&!stripStandardEqual(*x.values,*y->values)))return false;}return true;
}
static StripModuleFlatState stripDiscardClone(const StripModuleFlatState&a){StripModuleFlatState b;b.project=a.project;b.channel=a.channel;b.complete=a.complete;for(auto&x:a.rows){StripModuleFlatRow y;y.identity=x.identity;y.controller=x.controller;y.slot=x.slot;y.child=x.child;if(x.values)y.values=std::make_unique<StripStandardSnapshot>(*x.values);b.rows.push_back(std::move(y));}return b;}
static void stripDiscardOwnedEmptyGroup(FILE*f,void*channels,unsigned long long request,const char*tail){
 unsigned long long token=0;unsigned long pid=0;int used=0;const char*error=nullptr;bool submitted=false,restored=false,stable=false,released=false,typedEmptyObserved=false;
 auto&r=stripSameState;auto&e=stripStandardReceipt;auto&l=stripEmptyLoadReceipt;
 if(!tail||sscanf_s(tail,"receipt=%llu:pid=%lu:discard_owned_module=true%n",&token,&pid,&used)!=2||!used||tail[used]||!token||pid!=GetCurrentProcessId()){controlError(f,"invalid_owned_empty_group_discard_identity_or_confirmation");return;}
 bool associated=r.valid&&r.token==token&&r.sealed&&!r.submitted&&e.valid&&e.groupOwned&&l.valid&&r.selector.child==0&&r.selector.epoch==l.selector.epoch&&r.selector.serial==l.selector.serial&&r.selector.slot==l.selector.slot&&pluginUIDEqual(r.cid,l.cid)&&l.ownerLease.get()&&(uintptr_t)l.ownerLease.get()==l.before.project&&e.ownerLease.get()&&(uintptr_t)e.ownerLease.get()==l.before.project&&l.before.project==(uintptr_t)r.held.project&&stripSameOwnedEdit()&&stripDiscardFlatEqual(l.after,r.before);
 if(!associated){controlError(f,"owned_empty_group_discard_three_receipts_not_associated");return;}
 auto original=stripDiscardClone(l.before);const auto selector=r.selector;const auto cid=r.cid;StripReceiptOwnerLease lease;if(!lease.acquire((BridgeUnknown*)original.project)){controlError(f,"owned_empty_group_discard_project_lease_unavailable");return;}
 auto first=std::make_unique<StripMenuOwnerState>(),second=std::make_unique<StripMenuOwnerState>();BridgeUnknown*p=nullptr,*service=nullptr;
 auto cleanup=[&](){if(service)service->release();if(p)p->release();releaseStripMenuOwner(*first);releaseStripMenuOwner(*second);};
 auto receiptStill=[&](){return r.valid&&r.token==token&&r.sealed&&!r.submitted&&e.valid&&e.groupOwned&&l.valid&&stripSameOwnedEdit()&&stripDiscardFlatEqual(l.after,r.before);};
 auto currentExact=[&](StripMenuOwnerState&x){return receiptStill()&&stripSameIdentity(channels,false)&&STRIP_RECEIPT_CAPTURE(channels,selector,x,&error)&&stripModuleFlatEqual(r.after,x)&&stripModuleFlatEqual(original,x,selector.slot)&&stripModuleChildShape(x,selector.slot,1,true);};
 if(!currentExact(*first)){error=error?error:"owned_empty_group_discard_current_controlled_or_untargeted_changed";}
 else{void*channel=nullptr,*module=nullptr;NativePluginUID observed={};
  bool provider=STRIP_RECEIPT_PARENT(channels,selector,&channel,&module,&error)&&(p=STRIP_MODULE_PARAMETER(module,"effectType"))&&STRIP_MODULE_SUPPORTED(p)&&(service=STRIP_MODULE_SERVICE())&&STRIP_MODULE_GET(service,p,&observed)==OK&&pluginUIDEqual(observed,cid);
  if(!provider)error=error?error:"owned_empty_group_discard_provider_or_CID_changed";
  else if(!STRIP_MODULE_LOAD_JOURNAL(request,"explicit_discard_owned_group_before",selector,*first,cid))error="owned_empty_group_discard_before_journal_failed";
  else if(!currentExact(*second)||!stripMenuOwnerEqual(*first,*second)||STRIP_MODULE_GET(service,p,&observed)!=OK||!pluginUIDEqual(observed,cid))error=error?error:"owned_empty_group_discard_precommit_changed";
  else{
   submitted=true;STRIP_MODULE_CLEAR(p);
   NativePluginUID empty={};bool typedEmpty=STRIP_MODULE_GET(service,p,&empty)==1&&pluginUIDZero(empty)&&slot<float(*)(void*)>(p,28)(p)==0;typedEmptyObserved=typedEmpty;
   releaseStripMenuOwner(*first);releaseStripMenuOwner(*second);
   bool read1=STRIP_RECEIPT_CAPTURE(channels,selector,*first,&error);restored=typedEmpty&&read1&&stripModuleFlatEqual(original,*first)&&stripModuleChildShape(*first,selector.slot,0,false);
   bool read2=restored&&STRIP_RECEIPT_CAPTURE(channels,selector,*second,&error);stable=read2&&stripModuleFlatEqual(original,*second)&&stripMenuOwnerEqual(*first,*second)&&STRIP_MODULE_GET(service,p,&empty)==1&&pluginUIDZero(empty)&&slot<float(*)(void*)>(p,28)(p)==0;
   bool journal=STRIP_MODULE_LOAD_JOURNAL(request,"explicit_discard_owned_group_after",selector,*first,cid);
   if(stable&&journal&&receiptStill()){clearStripStandardReceipt();clearStripSameState();clearStripEmptyLoadReceipt();released=true;}else if(!error)error=!journal?"owned_empty_group_discard_after_journal_failed":"owned_empty_group_discard_empty_complete_recovery_unverified";
  }
 }
 fprintf(f,"\"ok\":%s,\"submitted\":%s,\"owned_module_discarded\":%s,\"empty_full_frame_restored\":%s,\"double_complete_empty_readback_stable\":%s,\"dependent_receipts_released\":%s,\"receipt_retained\":%s,\"same_instance_state_restored\":false,\"processor_original_state_verified\":false,\"restore_or_discard_replay_allowed\":false,\"receipt\":\"%llu\",\"error\":",released?"true":"false",submitted?"true":"false",typedEmptyObserved?"true":"false",restored?"true":"false",stable?"true":"false",released?"true":"false",r.valid&&r.token==token?"true":"false",token);jsonString(f,error);fputc('}',f);cleanup();
}

struct StripSameRestoreKernelResult{bool ok=false,restored=false,journal=false,frameOriginal=false,binaryOriginal=false,stableOriginal=false,controllerOwnOriginal=false;StripNativeStateApplyResult apply,finalMirror;StripSameCompletionResult completion;StripControllerOwnRestore ownApply;const char*error=nullptr;};
static StripSameRestoreKernelResult stripSameRestoreOriginalKernel(void*channels,unsigned long long request){
 StripSameRestoreKernelResult out;auto&r=stripSameState;auto&apply=out.apply;auto&finalMirror=out.finalMirror;auto&completion=out.completion;auto&ownApply=out.ownApply;auto&error=out.error;auto&ok=out.ok;auto&restored=out.restored;auto&journal=out.journal;auto&frameOriginal=out.frameOriginal;auto&binaryOriginal=out.binaryOriginal;auto&stableOriginal=out.stableOriginal;auto&controllerOwnOriginal=out.controllerOwnOriginal;
 StripStandardTarget guard;const char*guardError=nullptr;if(!STRIP_RECEIPT_ACQUIRE(channels,r.selector,guard,false,&guardError)||!STRIP_RECEIPT_SAME(channels,r.selector,r.held)){stripStandardRelease(guard);out.error=guardError?guardError:"strip_restore_temporary_owner_guard_unverified";return out;}
 StripMenuOwnerState after;std::vector<unsigned char>blob;
r.submitted=true;apply=stripNativeStateApply((BridgeUnknown*)r.held.node,r.blob,true);bool captured=STRIP_RECEIPT_CAPTURE(channels,r.selector,after,&error);
 bool applied=apply.providerVerified&&apply.componentAccepted&&apply.controllerAccepted&&apply.notificationAttempted&&apply.streamComplete&&captured&&stripSameIdentity(channels);
 bool observed=applied&&STRIP_MODULE_LOAD_JOURNAL(request,"same_instance_serialized_apply_observed",r.selector,after,r.cid);
 bool ownReady=observed;if(ownReady&&r.controllerBefore.complete){auto ownNow=stripControllerOwnCapture(r.held.controller);if(!stripControllerOwnEqual(ownNow,r.controllerBefore)){std::vector<unsigned char>priorOwnSetProcessor;ownReady=STRIP_BINARY_CAPTURE(channels,r.selector,priorOwnSetProcessor,&error)&&priorOwnSetProcessor==r.blob&&stripSameIdentity(channels);if(ownReady)ownApply=stripControllerOwnApply(r.held.controller,r.controllerBefore);ownReady=ownReady&&ownApply.accepted;if(!ownReady&&!error)error="strip_own_controller_setState_unverified";}}
 bool completed=ownReady&&stripModuleFlatEqual(r.before,after,r.selector.slot)&&stripSameCompleteControlled(channels,request,completion,&error);
 if(completed&&(ownApply.attempted||completion.attempted)){finalMirror=stripNativeHostMirrorOnly((BridgeUnknown*)r.held.node);completed=finalMirror.providerVerified&&finalMirror.notificationAttempted&&finalMirror.notificationAccepted&&stripSameIdentity(channels);if(!completed&&!error)error="strip_final_controller_host_mirror_unverified";}
 // Processor serialized bytes and all previously controlled fields remain exact
 // mandatory postconditions. Two complete stable samples, not controller-only.
 bool recaptured=completed&&STRIP_RECEIPT_CAPTURE(channels,r.selector,after,&error);
 frameOriginal=recaptured&&stripModuleFlatEqual(r.before,after);
 binaryOriginal=recaptured&&STRIP_BINARY_CAPTURE(channels,r.selector,blob,&error)&&blob==r.blob;
 if(frameOriginal&&binaryOriginal){StripMenuOwnerState second;std::vector<unsigned char>check;
  stableOriginal=STRIP_RECEIPT_CAPTURE(channels,r.selector,second,&error)&&stripModuleFlatEqual(r.before,second)&&stripMenuOwnerEqual(after,second)&&STRIP_BINARY_CAPTURE(channels,r.selector,check,&error)&&check==r.blob&&stripSameIdentity(channels);releaseStripMenuOwner(second);}
 if(stableOriginal&&r.controllerBefore.complete){auto own1=stripControllerOwnCapture(r.held.controller),own2=stripControllerOwnCapture(r.held.controller);controllerOwnOriginal=stripControllerOwnEqual(own1,r.controllerBefore)&&stripControllerOwnEqual(own1,own2);StripMenuOwnerState ownTail;std::vector<unsigned char>ownTailProcessor;bool ownTailExact=controllerOwnOriginal&&STRIP_RECEIPT_CAPTURE(channels,r.selector,ownTail,&error)&&stripModuleFlatEqual(r.before,ownTail)&&STRIP_BINARY_CAPTURE(channels,r.selector,ownTailProcessor,&error)&&ownTailProcessor==r.blob&&stripSameIdentity(channels,false);releaseStripMenuOwner(ownTail);stableOriginal=stableOriginal&&ownTailExact;}
 restored=applied&&completed&&frameOriginal&&binaryOriginal&&stableOriginal;journal=STRIP_MODULE_LOAD_JOURNAL(request,"same_instance_after_restore",r.selector,after,r.cid);ok=restored&&journal;if(!ok&&!error)error=apply.error?apply.error:!journal?"strip_state_after_journal_failed":"strip_state_full_recovery_unverified";
 releaseStripMenuOwner(after);stripStandardRelease(guard);return out;
}

// Explicit overwrite of a freshly reviewed current implicit state. This does not
// prove that processor changes came from our group or that its queue is drained.
static bool stripRollbackArchiveEqual(const std::wstring&path,const std::vector<unsigned char>&expected){
 if(path.empty()||expected.size()>16*1024*1024)return false;HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(f==INVALID_HANDLE_VALUE)return false;
 LARGE_INTEGER size{};DWORD count=0;std::vector<unsigned char>bytes(expected.size());bool ok=GetFileSizeEx(f,&size)&&size.QuadPart==(LONGLONG)expected.size()&&(bytes.empty()||(ReadFile(f,bytes.data(),(DWORD)bytes.size(),&count,nullptr)&&count==bytes.size()));CloseHandle(f);return ok&&bytes==expected;
}
#ifndef STRIP_ROLLBACK_ARCHIVE_EQUAL
#define STRIP_ROLLBACK_ARCHIVE_EQUAL stripRollbackArchiveEqual
#endif
static bool stripRollbackOriginalIntegrity(){auto&r=stripSameState;auto hash=stripBinaryIdentity(r.blob);return hash.valid&&r.hash.valid&&! compat_pins::compare(hash.digest,r.hash.digest,32)&&STRIP_ROLLBACK_ARCHIVE_EQUAL(r.archive,r.blob)&&(!r.controllerBefore.complete||STRIP_ROLLBACK_ARCHIVE_EQUAL(r.controllerArchive,r.controllerBefore.bytes));}
static bool stripRollbackReceipt(unsigned long long token){auto&r=stripSameState;return token&&r.valid&&r.token==token&&r.sealed&&!r.submitted&&stripStandardReceipt.valid&&stripStandardReceipt.groupOwned&&stripSameOwnedEdit();}
static bool stripRollbackCaptureCurrent(void*channels,unsigned long long receipt,StripModuleFlatState&all,std::vector<unsigned char>&blob,StripControllerOwnState&own,const char**error){
 auto&r=stripSameState;auto one=std::make_unique<StripMenuOwnerState>(),two=std::make_unique<StripMenuOwnerState>();std::vector<unsigned char>check;
 auto cleanup=[&](){releaseStripMenuOwner(*one);releaseStripMenuOwner(*two);};
 bool ok=stripRollbackReceipt(receipt)&&stripRollbackOriginalIntegrity()&&stripSameIdentity(channels,false)&&STRIP_RECEIPT_CAPTURE(channels,r.selector,*one,error)&&stripModuleFlatEqual(r.after,*one)&&stripModuleFlatEqual(r.before,*one,r.selector.slot)&&STRIP_BINARY_CAPTURE(channels,r.selector,blob,error)&&!blob.empty();
 if(ok){own=stripControllerOwnCapture(r.held.controller);ok=own.complete==r.controllerBefore.complete&&own.result==r.controllerBefore.result&&!(own.result==OK&&!own.complete);}
 if(ok){ok=STRIP_RECEIPT_CAPTURE(channels,r.selector,*two,error)&&stripModuleFlatEqual(r.after,*two)&&stripMenuOwnerEqual(*one,*two)&&STRIP_BINARY_CAPTURE(channels,r.selector,check,error)&&blob==check;if(ok){auto own2=stripControllerOwnCapture(r.held.controller);ok=stripControllerOwnEqual(own,own2);}}

 ok=ok&&stripRollbackReceipt(receipt)&&stripRollbackOriginalIntegrity()&&stripSameIdentity(channels,false);
 if(ok)all=stripModuleFlatten(*two);else if(!*error)*error="strip_group_rollback_original_or_current_full_roles_unverified";cleanup();return ok;
}
static void stripBaselineRollbackOperation(FILE*f,void*channels,unsigned long long request,const char*op){
 const char*error=nullptr;const char*planPrefix="plan_strip_group_baseline_rollback:receipt=";const char*applyPrefix="apply_strip_group_baseline_rollback:plan=";
 bool plan=!strncmp(op,planPrefix,strlen(planPrefix));unsigned long long token=0;unsigned long pid=0;char expected[65]{};int used=0;
 if(plan){const char*tail=op+strlen(planPrefix);if(sscanf_s(tail,"%llu:pid=%lu%n",&token,&pid,&used)!=2||!used||tail[used]||pid!=GetCurrentProcessId()||!stripRollbackReceipt(token)){controlError(f,"strip_group_rollback_plan_current_PID_owned_group_required");return;}
  clearStripBaselineRollbackPlan();auto candidate=std::make_unique<StripBaselineRollbackPlan>();bool ok=stripRollbackCaptureCurrent(channels,token,candidate->all,candidate->blob,candidate->own,&error);auto hash=stripBinaryIdentity(candidate->blob);ok=ok&&hash.valid;
  if(!ok){controlError(f,error?error:"strip_group_rollback_current_hash_unavailable");return;}
  candidate->valid=true;candidate->token=request;candidate->receipt=token;candidate->pid=pid;candidate->created=GetTickCount64();candidate->hash=hash;stripBaselineRollbackPlan=std::move(candidate);auto&p=*stripBaselineRollbackPlan;auto&r=stripSameState;char currentHash[65]{},sealedHash[65]{},originalHash[65]{};stripSameHashText(p.hash,currentHash);stripSameHashText(r.afterHash,sealedHash);stripSameHashText(r.hash,originalHash);
  fprintf(f,"\"ok\":true,\"read_only_project\":true,\"plan_token\":\"%llu\",\"receipt\":\"%llu\",\"pid_bound\":%lu,\"expires_after_ms\":30000,\"current_component_sha256\":\"%s\",\"sealed_component_sha256\":\"%s\",\"original_component_sha256\":\"%s\",\"component_double_read_stable\":true,\"full_controlled_group_after_exact\":true,\"untargeted_complete_original_frame_exact\":true,\"exact_owner_CID_instance_verified\":true,\"original_in_memory_state_integrity_verified\":true,\"archive_files_integrity_checked\":false,\"private_role_double_status_stable\":true,\"private_role_supported\":%s,\"private_role_get_result\":%d,\"implicit_component_change_attribution\":\"unknown\",\"processor_queue_drained_verified\":false,\"human_edit_safe\":false,\"atomic_snapshot_or_authorization\":false,\"historical_seal_rebound\":false,\"required_policy\":\"overwrite_current_implicit_state_with_original_archive\",\"sealed_vs_current\":",p.token,p.receipt,p.pid,currentHash,sealedHash,originalHash,p.own.complete?"true":"false",p.own.result);stripEmitStateDifference(f,r.afterBlob,p.blob);fputs(",\"submitted\":false,\"error\":null}",f);return;
 }
 if(strncmp(op,applyPrefix,strlen(applyPrefix))){controlError(f,"invalid_explicit_group_rollback_operation");return;}const char*tail=op+strlen(applyPrefix);if(sscanf_s(tail,"%llu:pid=%lu:sha=%64[0-9a-f]:policy=overwrite_current_implicit_state_with_original_archive%n",&token,&pid,expected,(unsigned)sizeof(expected),&used)!=3||!used||tail[used]||strlen(expected)!=64||pid!=GetCurrentProcessId()||!stripBaselineRollbackPlan||!stripBaselineRollbackPlan->valid||stripBaselineRollbackPlan->token!=token||stripBaselineRollbackPlan->pid!=pid){controlError(f,"strip_group_rollback_explicit_plan_PID_SHA_policy_required");return;}
 struct Busy{Busy(){stripBaselineRollbackApplying=true;}~Busy(){stripBaselineRollbackApplying=false;}}busy;
 auto p=std::move(stripBaselineRollbackPlan);p->valid=false;auto receipt=p->receipt;char plannedHash[65]{};stripSameHashText(p->hash,plannedHash);
 auto fresh=std::make_unique<StripModuleFlatState>();std::vector<unsigned char>blob;StripControllerOwnState own;bool cas=GetTickCount64()-p->created<=30000&&!strcmp(plannedHash,expected)&&stripRollbackCaptureCurrent(channels,receipt,*fresh,blob,own,&error)&&stripDiscardFlatEqual(p->all,*fresh)&&blob==p->blob&&stripControllerOwnEqual(p->own,own);
 if(!cas){fprintf(f,"\"ok\":false,\"submitted\":false,\"plan_consumed\":true,\"receipt_retained\":%s,\"restore_replay_allowed\":false,\"error\":",stripSameState.valid&&stripSameState.token==receipt?"true":"false");jsonString(f,error?error:"strip_group_rollback_plan_expired_or_fresh_CAS_changed");fputc('}',f);return;}
 // No historical snapshot is rebound. The explicit fresh-current CAS above is
 // this operation's precondition; old restore continues to require its old seal.
 auto journalFrame=std::make_unique<StripMenuOwnerState>();bool journalReady=STRIP_RECEIPT_CAPTURE(channels,stripSameState.selector,*journalFrame,&error)&&stripModuleFlatEqual(p->all,*journalFrame)&&STRIP_MODULE_LOAD_JOURNAL(request,"explicit_group_baseline_rollback_before",stripSameState.selector,*journalFrame,stripSameState.cid);releaseStripMenuOwner(*journalFrame);
 bool finalCAS=journalReady&&GetTickCount64()-p->created<=30000&&stripRollbackCaptureCurrent(channels,receipt,*fresh,blob,own,&error)&&stripDiscardFlatEqual(p->all,*fresh)&&blob==p->blob&&stripControllerOwnEqual(p->own,own);
 if(!finalCAS){fprintf(f,"\"ok\":false,\"submitted\":false,\"plan_consumed\":true,\"receipt_retained\":%s,\"restore_replay_allowed\":false,\"error\":",stripSameState.valid&&stripSameState.token==receipt?"true":"false");jsonString(f,error?error:"strip_group_rollback_final_precommit_changed");fputc('}',f);return;}
 auto result=stripSameRestoreOriginalKernel(channels,request);bool retained=stripSameState.valid&&stripSameState.token==receipt;
 fprintf(f,"\"ok\":%s,\"submitted\":%s,\"restore_submission_latched\":%s,\"plan_consumed\":true,\"receipt\":\"%llu\",\"component_submitted\":%s,\"component_accepted\":%s,\"controller_accepted\":%s,\"notification_attempted\":%s,\"notification_accepted\":%s,\"stream_complete\":%s,\"serialized_component_original_exact\":%s,\"complete_controlled_frame_original_exact\":%s,\"double_complete_original_readback_stable\":%s,\"controller_private_original_exact\":%s,\"missing_controlled_completion_attempted\":%s,\"missing_controlled_completion_verified\":%s,\"same_instance_serialized_and_controlled_recovery_verified\":%s,\"historical_seal_rebound\":false,\"implicit_component_change_attribution\":\"unknown\",\"processor_queue_drained_verified\":false,\"human_edit_safe\":false,\"explicit_overwrite_policy\":\"overwrite_current_implicit_state_with_original_archive\",\"restore_replay_allowed\":false,\"receipt_retained\":%s,\"error\":",result.ok?"true":"false",result.apply.componentSubmitted?"true":"false",retained&&stripSameState.submitted?"true":"false",receipt,result.apply.componentSubmitted?"true":"false",result.apply.componentAccepted?"true":"false",result.apply.controllerAccepted?"true":"false",result.apply.notificationAttempted?"true":"false",result.apply.notificationAccepted?"true":"false",result.apply.streamComplete?"true":"false",result.binaryOriginal?"true":"false",result.frameOriginal?"true":"false",result.stableOriginal?"true":"false",result.controllerOwnOriginal?"true":"false",result.completion.attempted?"true":"false",result.completion.complete?"true":"false",result.restored?"true":"false",result.ok?"false":retained?"true":"false");jsonString(f,result.error);fprintf(f,",\"controller_private_supported\":%s,\"controller_private_get_result\":%d,\"controller_private_setState_attempted\":%s,\"final_host_mirror_attempted\":%s,\"DSP_audio_verified\":false,\"native_undo_verified\":false,\"project_persistence_verified\":false",stripSameState.controllerBefore.complete?"true":"false",stripSameState.controllerBefore.result,result.ownApply.attempted?"true":"false",result.finalMirror.notificationAttempted?"true":"false");fputc('}',f);
 if(result.ok){clearStripStandardReceipt();clearStripSameState();}
}

static void stripGroupKeepOperation(FILE*f,void*channels,unsigned long long request,const char*op){
 const char*error=nullptr;const char*planPrefix="plan_strip_parameter_group_keep:receipt=";const char*applyPrefix="apply_strip_parameter_group_keep:plan=";
 bool plan=!strncmp(op,planPrefix,strlen(planPrefix));unsigned long long token=0;unsigned long pid=0;char expected[65]{};int used=0;
 if(plan){const char*tail=op+strlen(planPrefix);if(sscanf_s(tail,"%llu:pid=%lu%n",&token,&pid,&used)!=2||!used||tail[used]||pid!=GetCurrentProcessId()||!stripRollbackReceipt(token)){controlError(f,"strip_group_keep_plan_current_PID_owned_group_required");return;}
  clearStripBaselineRollbackPlan();auto candidate=std::make_unique<StripBaselineRollbackPlan>();bool ok=stripRollbackCaptureCurrent(channels,token,candidate->all,candidate->blob,candidate->own,&error);auto hash=stripBinaryIdentity(candidate->blob);ok=ok&&hash.valid;
  if(!ok){controlError(f,error?error:"strip_group_keep_current_hash_unavailable");return;}
  candidate->valid=true;candidate->token=request;candidate->receipt=token;candidate->pid=pid;candidate->created=GetTickCount64();candidate->hash=hash;stripGroupKeepPlan=std::move(candidate);auto&p=*stripGroupKeepPlan;auto&r=stripSameState;char currentHash[65]{},sealedHash[65]{},originalHash[65]{};stripSameHashText(p.hash,currentHash);stripSameHashText(r.afterHash,sealedHash);stripSameHashText(r.hash,originalHash);
  fprintf(f,"\"ok\":true,\"read_only_project\":true,\"plan_token\":\"%llu\",\"receipt\":\"%llu\",\"pid_bound\":%lu,\"expires_after_ms\":30000,\"current_component_sha256\":\"%s\",\"sealed_component_sha256\":\"%s\",\"original_component_sha256\":\"%s\",\"component_double_read_stable\":true,\"full_controlled_group_after_exact\":true,\"untargeted_complete_original_frame_exact\":true,\"exact_owner_CID_instance_verified\":true,\"original_in_memory_state_integrity_verified\":true,\"archive_files_integrity_checked\":false,\"private_role_double_status_stable\":true,\"private_role_supported\":%s,\"private_role_get_result\":%d,\"implicit_component_change_attribution\":\"unknown\",\"processor_queue_drained_verified\":false,\"human_edit_safe\":false,\"atomic_snapshot_or_authorization\":false,\"historical_seal_rebound\":false,\"required_policy\":\"retain_observed_current_implicit_state\",\"sealed_vs_current\":",p.token,p.receipt,p.pid,currentHash,sealedHash,originalHash,p.own.complete?"true":"false",p.own.result);stripEmitStateDifference(f,r.afterBlob,p.blob);fputs(",\"submitted\":false,\"error\":null}",f);return;
 }
 if(strncmp(op,applyPrefix,strlen(applyPrefix))){controlError(f,"invalid_explicit_group_rollback_operation");return;}const char*tail=op+strlen(applyPrefix);if(sscanf_s(tail,"%llu:pid=%lu:sha=%64[0-9a-f]:policy=retain_observed_current_implicit_state%n",&token,&pid,expected,(unsigned)sizeof(expected),&used)!=3||!used||tail[used]||strlen(expected)!=64||pid!=GetCurrentProcessId()||!stripGroupKeepPlan||!stripGroupKeepPlan->valid||stripGroupKeepPlan->token!=token||stripGroupKeepPlan->pid!=pid){controlError(f,"strip_group_keep_explicit_plan_PID_SHA_policy_required");return;}
 struct Busy{Busy(){stripBaselineRollbackApplying=true;}~Busy(){stripBaselineRollbackApplying=false;}}busy;
 auto p=std::move(stripGroupKeepPlan);p->valid=false;auto receipt=p->receipt;char plannedHash[65]{};stripSameHashText(p->hash,plannedHash);
 auto fresh=std::make_unique<StripModuleFlatState>();std::vector<unsigned char>blob;StripControllerOwnState own;bool cas=GetTickCount64()-p->created<=30000&&!strcmp(plannedHash,expected)&&stripRollbackCaptureCurrent(channels,receipt,*fresh,blob,own,&error)&&stripDiscardFlatEqual(p->all,*fresh)&&blob==p->blob&&stripControllerOwnEqual(p->own,own);
 if(!cas){fprintf(f,"\"ok\":false,\"submitted\":false,\"plan_consumed\":true,\"receipt_retained\":%s,\"restore_replay_allowed\":false,\"error\":",stripSameState.valid&&stripSameState.token==receipt?"true":"false");jsonString(f,error?error:"strip_group_keep_plan_expired_or_fresh_CAS_changed");fputc('}',f);return;}
 // No historical snapshot is rebound. The explicit fresh-current CAS above is
 // this operation's precondition; old restore continues to require its old seal.
 auto journalFrame=std::make_unique<StripMenuOwnerState>();bool journalReady=STRIP_RECEIPT_CAPTURE(channels,stripSameState.selector,*journalFrame,&error)&&stripModuleFlatEqual(p->all,*journalFrame)&&STRIP_MODULE_LOAD_JOURNAL(request,"explicit_group_keep_before",stripSameState.selector,*journalFrame,stripSameState.cid);releaseStripMenuOwner(*journalFrame);
 bool finalCAS=journalReady&&GetTickCount64()-p->created<=30000&&stripRollbackCaptureCurrent(channels,receipt,*fresh,blob,own,&error)&&stripDiscardFlatEqual(p->all,*fresh)&&blob==p->blob&&stripControllerOwnEqual(p->own,own);
 if(!finalCAS){fprintf(f,"\"ok\":false,\"submitted\":false,\"plan_consumed\":true,\"receipt_retained\":%s,\"restore_replay_allowed\":false,\"error\":",stripSameState.valid&&stripSameState.token==receipt?"true":"false");jsonString(f,error?error:"strip_group_keep_final_precommit_changed");fputc('}',f);return;}
 bool hadLoad=stripEmptyLoadReceipt.valid;clearStripStandardReceipt();clearStripSameState();
 fprintf(f,"\"ok\":true,\"submitted\":false,\"plan_consumed\":true,\"receipt\":\"%llu\",\"group_whole_receipts_released\":true,\"receipt_retained\":false,\"retained_current_component_sha256\":\"%s\",\"current_complete_frame_CAS_verified\":true,\"current_component_private_double_stable\":true,\"load_receipt_was_present\":%s,\"owned_empty_load_receipt_preserved\":%s,\"component_submitted\":false,\"controller_setter_attempted\":false,\"notification_attempted\":false,\"historical_seal_rebound\":false,\"implicit_component_change_attribution\":\"unknown\",\"processor_queue_drained_verified\":false,\"human_edit_safe\":false,\"original_state_restored\":false,\"explicit_keep_policy\":\"retain_observed_current_implicit_state\",\"DSP_audio_verified\":false,\"project_persistence_verified\":false,\"error\":null}",receipt,plannedHash,hadLoad?"true":"false",hadLoad&&stripEmptyLoadReceipt.valid?"true":"false");
}

static void stripSameStateOperation(FILE*f,void*channels,unsigned long long request,const char*op,bool verified,bool gui){
 int prechecks[13];for(auto&v:prechecks)v=-1;const char*precommitFailureStage=nullptr;
 const char*error=nullptr;bool ok=false,restored=false,journal=false;StripNativeStateApplyResult apply;StripSameCompletionResult completion;bool binaryOriginal=false,frameOriginal=false,stableOriginal=false,controllerOwnOriginal=false;StripControllerOwnRestore ownApply;StripNativeStateApplyResult finalMirror;
 if(!verified||!gui){fputs("\"ok\":false,\"submitted\":false,\"mutation_submitted\":false,\"error\":\"strip_state_requires_verified_GUI_profile\"}",f);return;}
 const char*keepPlan="plan_strip_parameter_group_keep:",*keepApply="apply_strip_parameter_group_keep:";if(!strncmp(op,keepPlan,strlen(keepPlan))||!strncmp(op,keepApply,strlen(keepApply))){stripGroupKeepOperation(f,channels,request,op);return;}
 const char*rollbackPlan="plan_strip_group_baseline_rollback:",*rollbackApply="apply_strip_group_baseline_rollback:";if(!strncmp(op,rollbackPlan,strlen(rollbackPlan))||!strncmp(op,rollbackApply,strlen(rollbackApply))){stripBaselineRollbackOperation(f,channels,request,op);return;}
 const char*discard="discard_owned_empty_strip_group:";if(!strncmp(op,discard,strlen(discard))){stripDiscardOwnedEmptyGroup(f,channels,request,op+strlen(discard));return;}
 const char*difference="inspect_strip_processing_state_difference:receipt=";if(!strncmp(op,difference,strlen(difference))){stripSameStateDifferenceOperation(f,channels,op+strlen(difference));return;}
 const char*capture="capture_strip_processing_state:";const char*seal="seal_strip_processing_state:receipt=";const char*restore="restore_strip_processing_state:receipt=";const char*release="release_strip_processing_state:receipt=";
 bool captureOp=!strncmp(op,capture,strlen(capture)),sealOp=!strncmp(op,seal,strlen(seal)),restoreOp=!strncmp(op,restore,strlen(restore)),releaseOp=!strncmp(op,release,strlen(release));
 if(captureOp){char wire[1024];if(strlen(op)>=768){controlError(f,"invalid_strip_state_request");return;}sprintf_s(wire,"inspect_strip_standard_parameters:%s:offset=0:limit=1",op+strlen(capture));StripStandardRequest parsed;if(!stripStandardParse(wire,parsed)){controlError(f,"invalid_strip_state_target");return;}ok=stripSameCapture(channels,parsed.target,request,&error);}
 else if(sealOp||restoreOp||releaseOp){unsigned long long token=0;char expected[65]={};int consumed=0;const char*tail=op+strlen(sealOp?seal:releaseOp?release:restore);int fields=!restoreOp?sscanf_s(tail,"%llu%n",&token,&consumed):sscanf_s(tail,"%llu:sha=%64[0-9a-f]%n",&token,expected,(unsigned)sizeof(expected),&consumed);
 if(fields!=(restoreOp?2:1)||tail[consumed]||!token||(restoreOp&&strlen(expected)!=64)||!stripSameState.valid||stripSameState.token!=token){controlError(f,"strip_state_invalid_or_stale_receipt");return;}
 if(releaseOp){auto&r=stripSameState;StripMenuOwnerState current;std::vector<unsigned char>blob;ok=!r.submitted&&!stripStandardReceipt.valid&&stripSameIdentity(channels)&&STRIP_RECEIPT_CAPTURE(channels,r.selector,current,&error)&&stripModuleFlatEqual(r.before,current)&&STRIP_BINARY_CAPTURE(channels,r.selector,blob,&error)&&blob==r.blob&&stripSameIdentity(channels);releaseStripMenuOwner(current);if(!ok&&!error)error="strip_state_release_requires_unchanged_original";}
 else if(sealOp)ok=stripSameSeal(channels,&error);
 else {auto&r=stripSameState;char actual[65]={};stripSameHashText(r.afterHash,actual);
 if(r.submitted)error="strip_state_restore_already_submitted_no_replay";
 else if(!r.sealed||strcmp(expected,actual)||!stripSameIdentity(channels)||!stripSameOwnedEdit())error="strip_state_expected_after_mismatch";
 else {StripMenuOwnerState current,after;std::vector<unsigned char>blob;auto integrity=stripBinaryIdentity(r.blob);
 auto check=[&](int i,const char*stage,auto predicate){prechecks[i]=predicate()?1:0;if(!prechecks[i])precommitFailureStage=stage;return prechecks[i]==1;};
 bool pre=check(0,"original_archive_integrity",[&](){return integrity.valid&&r.hash.valid&&! compat_pins::compare(integrity.digest,r.hash.digest,32);})
 &&check(1,"full_frame_read1",[&](){return STRIP_RECEIPT_CAPTURE(channels,r.selector,current,&error);})
 &&check(2,"full_frame_matches_sealed_read1",[&](){return stripModuleFlatEqual(r.after,current);})
 &&check(3,"component_read1",[&](){return STRIP_BINARY_CAPTURE(channels,r.selector,blob,&error);})
 &&check(4,"component_matches_sealed_read1",[&](){return blob==r.afterBlob;})
 &&check(5,"before_restore_journal",[&](){return STRIP_MODULE_LOAD_JOURNAL(request,"same_instance_before_restore",r.selector,current,r.cid);})
 &&check(6,"full_frame_read2",[&](){return STRIP_RECEIPT_CAPTURE(channels,r.selector,current,&error);})
 &&check(7,"full_frame_matches_sealed_read2",[&](){return stripModuleFlatEqual(r.after,current);})
 &&check(8,"component_read2",[&](){return STRIP_BINARY_CAPTURE(channels,r.selector,blob,&error);})
 &&check(9,"component_matches_sealed_read2",[&](){return blob==r.afterBlob;})
 &&check(10,"exact_instance_identity",[&](){return stripSameIdentity(channels);});
 if(pre){auto own1=stripControllerOwnCapture(r.held.controller),own2=stripControllerOwnCapture(r.held.controller);pre=check(11,"controller_private_matches_sealed",[&](){return stripControllerOwnEqual(own1,r.controllerAfter);})&&check(12,"controller_private_double_stable",[&](){return stripControllerOwnEqual(own1,own2);});}
 if(pre){auto result=stripSameRestoreOriginalKernel(channels,request);ok=result.ok;restored=result.restored;journal=result.journal;frameOriginal=result.frameOriginal;binaryOriginal=result.binaryOriginal;stableOriginal=result.stableOriginal;controllerOwnOriginal=result.controllerOwnOriginal;apply=result.apply;finalMirror=result.finalMirror;completion=std::move(result.completion);ownApply=result.ownApply;error=result.error;}
 else if(!error)error="strip_state_precommit_state_changed";
 releaseStripMenuOwner(current);releaseStripMenuOwner(after);}}
 }else{controlError(f,"invalid_strip_state_request");return;}
 fputs("\"precommit_checks\":{",f);const char*checkNames[]={"original_archive_integrity","full_frame_read1","full_frame_matches_sealed_read1","component_read1","component_matches_sealed_read1","before_restore_journal","full_frame_read2","full_frame_matches_sealed_read2","component_read2","component_matches_sealed_read2","exact_instance_identity","controller_private_matches_sealed","controller_private_double_stable"};for(int i=0;i<13;++i){if(i)fputc(',',f);jsonString(f,checkNames[i]);fputc(':',f);fputs(prechecks[i]<0?"null":prechecks[i]?"true":"false",f);}fputs("},\"precommit_failure_stage\":",f);jsonString(f,precommitFailureStage);fputc(',',f);
 auto&r=stripSameState;char controllerHash[65]={};auto ownHash=stripBinaryIdentity(r.controllerBefore.bytes);stripSameHashText(ownHash,controllerHash);char hash[65]={},afterHash[65]={};stripSameHashText(r.hash,hash);stripSameHashText(r.afterHash,afterHash);
 fprintf(f,"\"track_id\":\"%llx-%u\",\"section\":\"Strips\",\"slot\":%d,\"child\":%d,",r.selector.epoch,r.selector.serial,r.selector.slot,r.selector.child);
 fprintf(f,"\"missing_controlled_completion_attempted\":%s,\"missing_controlled_completion_verified\":%s,\"serialized_component_original_exact\":%s,\"complete_controlled_frame_original_exact\":%s,\"double_complete_original_readback_stable\":%s,\"missing_controlled_writes\":[",completion.attempted?"true":"false",completion.complete?"true":"false",binaryOriginal?"true":"false",frameOriginal?"true":"false",stableOriginal?"true":"false");
 for(size_t i=0;i<completion.writes.size();++i){if(i)fputc(',',f);auto&w=completion.writes[i];auto&g=w.gesture;fprintf(f,"{\"parameter_id\":%u,\"observed_normalized\":%.17g,\"original_normalized\":%.17g,\"begin_result\":%d,\"set_result\":%d,\"perform_result\":%d,\"end_result\":%d,\"host_notification_attempted\":%s}",w.id,w.before,w.wanted,g.begin,g.set,g.perform,g.end,g.notificationAttempted?"true":"false");}fputs("],",f);
 fprintf(f,"\"controller_private_state_bytes\":%zu,\"controller_private_state_sha256\":\"%s\",\"controller_private_state_captured\":%s,\"controller_private_state_get_result\":%d,\"controller_private_setState_attempted\":%s,\"controller_private_setState_result\":%d,\"controller_private_original_exact\":%s,\"missing_controlled_restore_role\":\"official_IEditController_only_no_processor_edit_gesture\",\"final_host_mirror_attempted\":%s,",r.controllerBefore.bytes.size(),controllerHash,r.controllerBefore.complete?"true":"false",r.controllerBefore.result,ownApply.attempted?"true":"false",ownApply.result,controllerOwnOriginal?"true":"false",finalMirror.notificationAttempted?"true":"false");
 fprintf(f,"\"ok\":%s,\"receipt\":\"%llu\",\"capture_complete\":%s,\"state_bytes\":%zu,\"state_sha256\":\"%s\",\"after_sealed\":%s,\"expected_current_sha256\":\"%s\",\"same_instance_serialized_and_controlled_recovery_verified\":%s,\"component_submitted\":%s,\"component_accepted\":%s,\"controller_accepted\":%s,\"notification_attempted\":%s,\"notification_accepted\":%s,\"stream_complete\":%s,\"native_host_edit_gesture_suppressed\":%s,\"DSP_audio_verified\":false,\"native_undo_verified\":false,\"project_persistence_verified\":false,\"restore_replay_allowed\":false,\"receipt_retained\":%s,\"error\":",ok?"true":"false",r.token,r.valid?"true":"false",r.blob.size(),hash,r.sealed?"true":"false",afterHash,restored?"true":"false",apply.componentSubmitted?"true":"false",apply.componentAccepted?"true":"false",apply.controllerAccepted?"true":"false",apply.notificationAttempted?"true":"false",apply.notificationAccepted?"true":"false",apply.streamComplete?"true":"false",apply.hostEditGestureSuppressed?"true":"false",ok&&(restoreOp||releaseOp)?"false":r.valid?"true":"false");
 if(error)jsonString(f,error);else fputs("null",f);fputc('}',f);
 if(ok&&restoreOp){clearStripStandardReceipt();clearStripSameState();}else if(ok&&releaseOp)clearStripSameState();
}
