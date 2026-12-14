#include "bridge-edit-ambient.hpp"
// Disposable LLM_TEST only. A transaction/Undo proof, not general track CRUD.
static const UID editAggregateID={0x18,0x25,0x32,0x3f,0xf4,0x90,0x2a,0x46,0xb9,0xe9,0x53,0x5c,0x45,0x4c,0x26,0x5e};
static bool copiedEventName(BridgeUnknown* event,wchar_t* out){
    using Name=const wchar_t*(*)(void*);
    const wchar_t* name=slot<Name>(event,10)(event);
    if(!name)return false;
    for(int i=0;i<256;++i){if(!readableNative(name+i,sizeof(wchar_t)))return false;out[i]=name[i];if(!name[i])return true;}
    out[255]=0;return false;
}
static bool supportedHistoryEntry(void* entry){
    void* vt=nullptr;if(!nativePointerAt(entry,0,&vt))return false;
#ifndef CUBASE_BRIDGE_TEST
    // THE GUndoEntry CLASS, MEASURED 2026-10-20 (round 69).
    //
    // This compared against 0x61c3450, which is a vtable in BOTH builds and is therefore NOT the history
    // entry of this build: 0x62a6830 is a vtable only in the installed image (leading run 0 in 15.0.6, 16
    // in 15.0.30), and the host itself reported the live top entry's vtable as exactly 0x62a6830
    // (`inspect_project_history_command_tree` -> entry_vtable_rva "62a6830", entry_state 1, one node,
    // two observations equal). With the wrong constant every `history_ownership` test failed, which is why
    // EVERY self-undoing operation (track create, note insert, rename) left its receipt in place.
    if(vt!=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+0x62a6830)return false;
#endif
    return readableNative(vt,3*sizeof(void*));
}
static bool ownedHistoryLabel(void* entry,const wchar_t* expected,int32_t expectedState=1){
    if(!supportedHistoryEntry(entry))return false;
    auto bytes=reinterpret_cast<unsigned char*>(entry);
    if(!readableNative(bytes+0x40,4)||!readableNative(bytes+0x88,4))return false;
    int32_t state=0;uint32_t flags=0;memcpy(&state,bytes+0x40,4);memcpy(&flags,bytes+0x88,4);
    size_t n=wcslen(expected);if(state!=expectedState||!(flags&0x40000000)||(flags&0x3fffffff)!=n||n>255)return false;
    void* text=nullptr;if(!nativePointerAt(entry,0x80,&text)||!readableNative(text,n*sizeof(wchar_t)))return false;
    return ! compat_pins::compare(text,expected,n*sizeof(wchar_t));
}
static void emitRenameWideJson(FILE* f,const wchar_t* text){
    if(!text){fputs("null",f);return;}fputc('"',f);
    for(const wchar_t* p=text;*p;++p){unsigned int ch=static_cast<unsigned int>(*p);
        if(ch>=32&&ch<127&&ch!='"'&&ch!='\\')fputc(static_cast<int>(ch),f);
        else fprintf(f,"\\u%04x",ch);
    }fputc('"',f);
}
static void testProjectRenameUndo(FILE* f,unsigned long long id,bool keepForReview=false){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    using Context=BridgeUnknown*(*)(void*,void*);
    using Mode=Result(*)(void*,int32_t);using Rename=Result(*)(void*,void*,const wchar_t*,void*);
    using Submit=void(*)(void*,void*,const wchar_t*);
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);
    BridgeUnknown *project=currentProjectOwned(),*rootEvent=nullptr,*iterator=nullptr,*target=nullptr,*context=nullptr,*edit=nullptr;
    BridgeUnknown *beforeOwned=nullptr,*afterOwned=nullptr;
    auto cleanup=[&](){if(edit)edit->release();if(afterOwned)afterOwned->release();if(beforeOwned)beforeOwned->release();if(context)context->release();if(target)target->release();if(iterator)iterator->release();if(rootEvent)rootEvent->release();if(project)project->release();};
    auto fail=[&](const char* e){cleanup();controlError(f,e);};
    if(!project){fail("no_current_project");return;}
    const char* error=nullptr;void* history=checkedProjectHistory(project,&error);
    if(!history){fail(error);return;}
    if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){fail("project_history_inhibited_or_grouped");return;}
    if(project->query(genericEventID,reinterpret_cast<void**>(&rootEvent))!=OK||!rootEvent){fail("project_event_interface_unavailable");return;}
    iterator=slot<Iterator>(rootEvent,28)(rootEvent);
    if(!iterator){fail("project_iterator_unavailable");return;}
    int visited=0,matches=0;
    while(visited<512&&!slot<End>(iterator,4)(iterator)){
        ++visited;BridgeUnknown* child=slot<Next>(iterator,3)(iterator);if(!child)continue;
        BridgeUnknown *event=nullptr,*track=nullptr;
        Result er=child->query(genericEventID,reinterpret_cast<void**>(&event));
        Result tr=child->query(trackCompatibleID,reinterpret_cast<void**>(&track));
        wchar_t name[256]={};
        if(er==OK&&event&&tr==OK&&track&&copiedEventName(event,name)&&!wcscmp(name,L"LLM_TEST")){
            ++matches;if(!target){target=event;event=nullptr;}
        }
        if(track)track->release();if(event)event->release();
    }
    if(!slot<End>(iterator,4)(iterator)||matches!=1){fail("require_exactly_one_LLM_TEST_project_track");return;}
    // Parent/root context names the track. A child context belongs to its contents.
    context=slot<Context>(project,16)(project,nullptr);
    if(!context){fail("root_edit_context_unavailable");return;}
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,reinterpret_cast<void**>(&edit));
    if(r!=OK||!edit){fail("edit_aggregate_unavailable");return;}
#ifndef CUBASE_BRIDGE_TEST
    void* editVt=nullptr;
    if(!nativePointerAt(edit,0,&editVt)||editVt!=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+0x61d3c30){fail("unsupported_edit_aggregate_vtable");return;}
#endif
    if(slot<Mode>(edit,3)(edit,0)!=OK){fail("edit_mode_zero_rejected");return;}
    wchar_t renamed[256]={},label[256]={},observed[256]={};
    swprintf_s(renamed,L"LLM_TEST__CODEX_%llu",id);
    swprintf_s(label,L"Codex native rename proof %llu",id);
    void* beforeTop=bridge_edit::top<Entry>(history);
    if(beforeTop){
        if(!supportedHistoryEntry(beforeTop)){fail("unsupported_previous_history_entry");return;}
        // Main entry vtable 61c3450 slots 1/2 are 3968e50/3968e70,
        // standard reference increment/decrement; retaining prevents address reuse.
        beforeOwned=reinterpret_cast<BridgeUnknown*>(beforeTop);beforeOwned->addRef();
    }
    auto sameProjectHistory=[&](){
        BridgeUnknown* now=currentProjectOwned();const char* why=nullptr;
        bool same=now==project&&now&&checkedProjectHistory(now,&why)==history;
        if(now)now->release();return same;
    };
    // Journal must exist before queuing/submitting any edit.
    wchar_t path[1024];swprintf_s(path,L"%lsproject-rename-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,path,L"ab");
    if(!journal){fail("rename_journal_unavailable");return;}
    fprintf(journal,"{\"id\":%llu,\"phase\":\"before\",\"track\":\"LLM_TEST\",\"pid\":%lu}\n",id,GetCurrentProcessId());fflush(journal);_commit(_fileno(journal));
    Result queued=slot<Rename>(target,11)(target,context,renamed,edit);
    bool deferred=copiedEventName(target,observed)&&!wcscmp(observed,L"LLM_TEST");
    bool submitted=false,ownership=false,undoCalled=false,undoResult=false,compensated=false;
    if(queued==OK&&deferred&&sameProjectHistory()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==beforeTop){
        bridge_edit::submit(edit,project,label);submitted=true;
        bool changed=copiedEventName(target,observed)&&!wcscmp(observed,renamed);
        void* newTop=bridge_edit::top<Entry>(history);
        ownership=newTop&&newTop!=beforeTop&&ownedHistoryLabel(newTop,label);
        if(ownership){afterOwned=reinterpret_cast<BridgeUnknown*>(newTop);afterOwned->addRef();}
        if(!keepForReview&&changed&&ownership&&sameProjectHistory()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==newTop&&ownedHistoryLabel(newTop,label)){
            fprintf(journal,"{\"id\":%llu,\"phase\":\"before_native_undo\",\"history_label_verified\":true}\n",id);fflush(journal);_commit(_fileno(journal));
            undoCalled=true;undoResult=bridge_edit::step<Flag>(history,5);
        }
    }
    bool nameReadable=copiedEventName(target,observed);
    bool restored=nameReadable&&!wcscmp(observed,L"LLM_TEST");
    if(keepForReview){
        // A separate fresh readback proves the retained state. Never undo or
        // compensate this branch, including failed/deferred/foreign-change cases.
        bool kept=queued==OK&&deferred&&submitted&&ownership&&nameReadable&&
            !wcscmp(observed,renamed)&&sameProjectHistory()&&
            !bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&afterOwned&&
            bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label);
        bool mayRemain=!nameReadable||!restored;
        fprintf(journal,"{\"id\":%llu,\"phase\":\"finished_keep_for_review\",\"ok\":%s,\"retained_for_review\":%s,\"change_may_remain\":%s}\n",id,kept?"true":"false",kept?"true":"false",mayRemain?"true":"false");
        fflush(journal);_commit(_fileno(journal));fclose(journal);
        fprintf(f,"\"ok\":%s,\"keep_for_review_requested\":true,\"retained_for_review\":%s,\"change_may_remain\":%s,\"queued_result\":%d,\"deferred_before_submit\":%s,\"submitted\":%s,\"history_label_verified\":%s,\"native_undo_called\":false,\"native_undo_result\":false,\"compensating_restore_used\":false,\"project_saved\":false,\"actual_track_name\":",kept?"true":"false",kept?"true":"false",mayRemain?"true":"false",queued,deferred?"true":"false",submitted?"true":"false",kept?"true":"false");
        emitRenameWideJson(f,nameReadable?observed:nullptr);fputs(",\"history_label\":",f);emitRenameWideJson(f,label);fputc('}',f);
        cleanup();return;
    }
    // If verification fails, restore only this retained target's known name.
    // This fallback is explicitly not credited as a native Undo success.
    if(!restored&&nameReadable&&!wcscmp(observed,renamed)&&sameProjectHistory()){
        slot<Rename>(target,11)(target,context,L"LLM_TEST",nullptr);
        restored=copiedEventName(target,observed)&&!wcscmp(observed,L"LLM_TEST");compensated=true;
    }
    bool historyRestored=sameProjectHistory()&&bridge_edit::top<Entry>(history)==beforeTop;
    bool redoVerified=afterOwned&&bridge_edit::redo<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label,2);
    bool ok=queued==OK&&deferred&&submitted&&ownership&&undoCalled&&undoResult&&restored&&historyRestored&&redoVerified&&!compensated;
    fprintf(f,"\"redo_probe_verified\":%s,",redoVerified?"true":"false");
    fprintf(journal,"{\"id\":%llu,\"phase\":\"finished\",\"ok\":%s,\"name_restored\":%s,\"history_restored\":%s,\"compensated\":%s}\n",id,ok?"true":"false",restored?"true":"false",historyRestored?"true":"false",compensated?"true":"false");fclose(journal);
    fprintf(f,"\"ok\":%s,\"track\":\"LLM_TEST\",\"queued_result\":%d,\"deferred_before_submit\":%s,\"submitted\":%s,\"history_label_verified\":%s,\"native_undo_called\":%s,\"native_undo_result\":%s,\"name_restored\":%s,\"history_restored\":%s,\"compensating_restore_used\":%s,\"redo_history_may_contain_probe\":%s,\"project_saved\":false}",ok?"true":"false",queued,deferred?"true":"false",submitted?"true":"false",ownership?"true":"false",undoCalled?"true":"false",undoResult?"true":"false",restored?"true":"false",historyRestored?"true":"false",compensated?"true":"false",undoCalled?"true":"false");
    cleanup();
}
