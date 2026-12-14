#pragma once
// Retain Instrument load ownership only. Original loader never captured instance identity.
static void retainInstrumentLoadReceiptRequest(FILE*f,void*channels,unsigned long long requestId,const char*op,bool knownCleanupOnlyPending){
 auto refuse=[&](const char*e){fputs("\"ok\":false,\"receipt_released\":false,\"plugin_changed\":false,\"native_submit_called\":false,\"error\":",f);jsonString(f,e);fputc('}',f);};
 unsigned long long epoch=0,number=0,root=0;unsigned pid=0;int n=0;
 if(!op||sscanf(op,"retain_tool_plugin:%llx-%llu:expected_pid=%u:expected_root=%llx:location=instrument%n",&epoch,&number,&pid,&root,&n)!=4||!n||op[n]||!epoch||!number||!root||!pid){refuse("invalid_instrument_retain_scope");return;}
 char canonical[240];snprintf(canonical,sizeof(canonical),"retain_tool_plugin:%llx-%llu:expected_pid=%u:expected_root=%llx:location=instrument",epoch,number,pid,root);
 if(strcmp(canonical,op)||epoch!=controlEpoch||pid!=GetCurrentProcessId()){refuse("stale_instrument_retain_session_or_PID");return;}
 if(!knownCleanupOnlyPending){refuse("retain_requires_only_verified_original_plugin_cleanup_receipts_finish_mutation_or_unknown_receipts_first");return;}
 InstrumentLoadReceipt*r=nullptr;for(auto&v:instrumentLoadReceipts)if(v.live&&v.number==number&&v.epoch==epoch){if(r){refuse("duplicate_instrument_load_receipt");return;}r=&v;}
 if(!r){refuse("unknown_instrument_load_receipt");return;}
 InstrumentLoadRefs refs={};refs.project=pluginCurrentProjectIdentity();refs.identity=r->channel;if(refs.identity)refs.identity->addRef();
 const NativePluginUID cid=r->cid;void*target=pluginResolveChannel(channels,0,refs.identity);
 auto matches=[&](){auto raw=currentProjectOwned();bool same=raw&&(uintptr_t)raw==root;if(raw)raw->release();if(!same||!refs.project||!pluginSameProject(refs.project)||pluginResolveChannel(channels,0,refs.identity)!=target||!target)return false;auto p=parameter(target,"effectType");auto s=pluginSelectionService();NativePluginUID now={};bool ok=p&&s&&effectTypeParameterSupported(p)&&readPluginSelection(s,p,&now)==OK&&pluginUIDEqual(now,cid);if(s)s->release();if(p)p->release();return ok;};
 if(refs.project!=r->project||!matches()){instrumentLoadRelease(refs);refuse("instrument_retain_project_channel_or_CID_changed");return;}
 wchar_t path[1024];swprintf_s(path,L"%lsinstrument-load-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");if(!j){instrumentLoadRelease(refs);refuse("instrument_journal_unavailable");return;}
 bool durable=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"retain_before\",\"location\":\"instrument\",\"receipt\":\"%llx-%llu\"}\n",requestId,epoch,number));
 if(!durable||!matches()){fclose(j);instrumentLoadRelease(refs);refuse(durable?"instrument_retain_scope_changed_before_release":"instrument_journal_commit_failed");return;}
 instrumentLoadReleaseReceipt(*r);bool kept=matches();bool finished=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"retain_finished\",\"receipt\":\"%llx-%llu\",\"receipt_released\":true,\"same_channel_CID_present\":%s}\n",requestId,epoch,number,kept?"true":"false"));fclose(j);instrumentLoadRelease(refs);
 fprintf(f,"\"ok\":%s,\"location\":\"instrument\",\"receipt_namespace\":\"instrument_load_retained_receipt\",\"receipt_released\":true,\"original_receipt\":\"%llx-%llu\",\"same_channel_CID_present\":%s,\"original_load_instance_identity_verified\":false,\"same_CID_replacement_detectable\":false,\"plugin_changed\":false,\"plugin_removed\":false,\"native_submit_called\":false,\"native_undo_called\":false,\"project_saved\":false,\"result_unknown\":%s,\"error\":",kept&&finished?"true":"false",epoch,number,kept?"true":"false",kept&&finished?"false":"true");if(!kept)jsonString(f,"instrument_retain_post_release_scope_unverified");else if(!finished)jsonString(f,"instrument_retain_finished_journal_failed_receipt_already_released");else fputs("null",f);fputc('}',f);
}
