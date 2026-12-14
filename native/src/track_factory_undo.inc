#include "bridge-edit-ambient.hpp"
// UNDO a track this bridge created -- through the project's OWN history, attributed by LABEL.
//
// WHY THIS EXISTS. `create_track_factory` can create a track and, with `:keep`, leave it in place so a
// follow-up measurement can inspect it. The only way to remove it afterwards is an `Edit|Undo` DISPATCH,
// and that is disqualified twice over:
//
//   * it is UNATTRIBUTABLE. An earlier agent on this project removed its own marker with three
//     `Edit|Undo` dispatches and could not prove all three were its own; the repository records that.
//   * the link between one dispatch and one history entry is not readable, so "undo once" is an
//     assumption about what sits on the top of the stack.
//
// The project's history object answers both, and `track_create_probe.inc` already drives it. The accessor
// is `ownedHistoryLabel`, whose ABI -- read from `project_rename_probe.inc` -- is:
//
//     entry + 0x00  vtable, pinned to base+0x62a6830
//     entry + 0x40  int32 state          (1 = this entry is the live/committed one)
//     entry + 0x80  wchar_t* label text
//     entry + 0x88  uint32 flags         bit 30 set, low 30 bits = the label LENGTH
//
// Ownership is therefore an EQUALITY test against a string only this code writes, which makes the
// operation structurally incapable of reverting somebody else's edit. The gate is not "the top is
// probably mine".
//
// THE LABEL IS SUPPLIED BY THE CALLER, and that is a correction to this file's first version. That
// version rebuilt the label from an id, and it was wrong: the label contains the request id the CREATE
// operation was given, which the caller cannot know in advance -- so no caller could ever have produced
// a matching label and the operation could never have undone anything. The create now RETURNS the label
// (`undo_label` in its reply) and this operation takes it back verbatim.
//
// It is still not a blank cheque: the label must additionally begin with `Codex track creation proof `
// or `Codex folder track creation proof `, i.e. the exact prefix `createTrackFactory` builds. So a caller
// cannot point this at an arbitrary history entry by supplying its label.
//
// VERIFICATION IS INDEPENDENT OF THE UNDO. The history's undo returns whether it RAN, not whether the
// track is gone. So the reply reports `undo_result`, `history_top_moved`, and whether the redo entry
// (slot 8) is now the entry that was undone -- and it tells the caller to confirm the track's absence
// with an OUTSIDE read, because a census taken inside this operation would measure the state the undo
// left rather than the state an independent reader sees.
//
// WIRE: undo_bridge_track:<percent-encoded label from the create reply>

static const char* const bridgeTrackLabelPrefix="Codex ";
static const char* const bridgeTrackLabelSuffix=" track creation proof ";

// Does this label look like one `createTrackFactory` built? A prefix/suffix test on the TWO pieces that
// are fixed, so the varying pid and id in the middle are the caller's to supply and cannot be forged
// into a different shape.
static bool bridgeLabelShapeOk(const wchar_t* label){
    if(!label)return false;
    const size_t length=wcslen(label);
    if(length<16||length>255)return false;
    static const wchar_t* const prefix=L"Codex ";
    static const wchar_t* const suffix=L" track creation proof ";
    const size_t prefixLength=wcslen(prefix),suffixLength=wcslen(suffix);
    if(length<=prefixLength+suffixLength)return false;
    if(wcsncmp(label,prefix,prefixLength))return false;
    // The suffix must appear AFTER the prefix, and the characters between must be a kind word.
    const wchar_t* found=wcsstr(label+prefixLength,suffix);
    if(!found)return false;
    const size_t kindLength=static_cast<size_t>(found-(label+prefixLength));
    if(kindLength==0||kindLength>8)return false;
    for(size_t index=0;index<kindLength;++index){
        const wchar_t c=label[prefixLength+index];
        if(c<L'a'||c>L'z')return false;
    }
    return true;
}

static void undoBridgeTrack(FILE* f,const char* argument){
    using Entry=void*(*)(void*);
    using Flag=bool(*)(void*);

    // The label arrives percent-encoded because the mailbox reads ONE whitespace-delimited token, and
    // the label contains spaces. `percentDecodeInPlace` is the bridge's own decoder and is used by the
    // command path already.
    static char buffer[512]={0};
    buffer[0]=0;
    if(argument&&*argument){
        if(strlen(argument)>=sizeof(buffer)){controlError(f,"undo_bridge_track_argument_too_long_refused_not_truncated");return;}   // build 46: was a silent truncation to a shorter, still-parsable request
        strncpy_s(buffer,sizeof(buffer),argument,_TRUNCATE);
        percentDecodeInPlace(buffer);
    }
    if(!buffer[0]){
        fputs("\"ok\":false,\"error\":\"label_required\","
              "\"why\":\"the label is the attribution token. `create_track_factory` returns it as "
              "`undo_label`; without it there is no way to tell this bridge's creation from any other "
              "edit, and this operation will not guess.\"}",f);
        return;
    }

    // The label is the caller's text, so it is widened with a bound rather than trusted.
    wchar_t label[256]={0};
    {
        size_t index=0;
        for(const unsigned char* p=reinterpret_cast<const unsigned char*>(buffer);
            *p&&index+1<sizeof(label)/sizeof(label[0]);++p){
            label[index++]=static_cast<wchar_t>(*p);
        }
        label[index]=0;
    }
    if(!bridgeLabelShapeOk(label)){
        fprintf(f,"\"ok\":false,\"error\":\"label_does_not_have_this_bridge's_shape\","
                  "\"supplied\":\"%s\","
                  "\"expected_shape\":\"Codex <kind> track creation proof <pid> <id>\"}",buffer);
        return;
    }

    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    const char* error=nullptr;
    void* history=checkedProjectHistory(project,&error);
    if(!history){
        project->release();
        fprintf(f,"\"ok\":false,\"error\":\"project_history_unavailable\",\"detail\":\"%s\"}",
                error?error:"no detail");
        return;
    }
    if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){
        project->release();
        fputs("\"ok\":false,\"error\":\"project_history_inhibited_or_grouped\","
              "\"why\":\"the history is grouped or inhibited, so one undo could revert more than one "
              "entry or none, and the result could not be attributed\"}",f);
        return;
    }

    void* beforeTop=bridge_edit::top<Entry>(history);
    const bool owned=beforeTop&&ownedHistoryLabel(beforeTop,label);

    fprintf(f,"\"ok\":true,\"read_only\":false,"
              "\"method\":\"undo through the project's OWN history. Ownership is an EQUALITY test "
              "against the label the create returned, so this can never revert an edit it did not "
              "make; then history slot 5; then the top is compared and the redo entry is read.\","
              "\"history_present\":true,\"history_inhibited\":false,"
              "\"top_is_bridge_owned\":%s,",owned?"true":"false");

    if(!owned){
        project->release();
        fputs("\"undo_performed\":false,"
              "\"refusal\":\"the current history top does not carry the supplied label, so it belongs "
              "to a different edit -- the user's, another agent's, or a different creation of our own. "
              "Nothing was popped.\"}",f);
        return;
    }

    const bool called=bridge_edit::step<Flag>(history,5);
    void* afterTop=bridge_edit::top<Entry>(history);
    const bool moved=afterTop!=beforeTop;
    // Slot 8 is the redo entry: after a correct undo it should BE the entry that was undone. A second,
    // independent sign that the stack moved in the intended direction rather than sideways.
    void* redoEntry=bridge_edit::redo<Entry>(history);
    const bool redoIsTheUndoneEntry=redoEntry==beforeTop;

    fprintf(f,"\"undo_called\":true,\"undo_result\":%s,\"history_top_moved\":%s,"
              "\"redo_entry_is_the_undone_entry\":%s,",
            called?"true":"false",moved?"true":"false",redoIsTheUndoneEntry?"true":"false");
    if(called&&moved&&redoIsTheUndoneEntry){
        fputs("\"verdict\":\"the undo ran, the history top changed, and the redo entry is the entry "
              "that was undone. STILL CONFIRM THE TRACK IS GONE WITH AN OUTSIDE READ: this reply "
              "describes the history, not the project.\",",f);
    }else if(called&&moved){
        fputs("\"verdict\":\"the undo ran and the top moved, but the redo entry is NOT the undone entry. "
              "That can happen when the history groups entries, and it means the track's absence must be "
              "established by a read rather than inferred.\",",f);
    }else{
        fputs("\"verdict\":\"the undo did NOT move the history top. Either it refused or it was a no-op, "
              "so the track is most likely still present and this must not be reported as a successful "
              "removal.\",",f);
    }
    fputs("\"next_step\":\"confirm with an outside read -- inspect_nested_project for the generated "
          "name, or a channel list for the new track name\"}",f);
    project->release();
}
