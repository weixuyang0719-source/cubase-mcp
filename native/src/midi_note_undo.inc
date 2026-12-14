#include "bridge-edit-ambient.hpp"
// UNDO a MIDI-note insertion this bridge made and KEPT -- through the project's OWN history, by the
// label the insert returned.
//
// WHY THIS FILE EXISTS AND WHY IT IS NOT `undo_bridge_track`. The keep form of `insert_midi_notes`
// leaves one MIDI track holding the caller's notes in the user's project. Leaving an edit behind with
// no way to take it back would be the "a mutating tool whose reply does not state its undo" defect one
// level worse: a mutating tool whose undo does not EXIST. `undo_bridge_track` is the right SHAPE but
// the wrong GATE for this edit, and the difference is measured rather than stylistic:
//
//   * its `bridgeLabelShapeOk` accepts only `Codex <kind> track creation proof <pid> <id>` with
//     `kindLength <= 8`. The MIDI-note label is `Codex MIDI note insert <pid> <id>`, whose kind is
//     `MIDI note insert` -- 16 characters. Widening that function would silently change what
//     `undo_bridge_track` accepts for the track orders this repository already relies on, so it is
//     left exactly as it is and the MIDI-note one gets its own test below.
//   * the two labels are built by two different operations and an undo must be able to say WHICH edit
//     it is willing to pop. One function accepting both shapes would answer "yes, this is a bridge
//     label" to a label it cannot attribute to an operation, which is the weaker claim.
//
// THE GATE IS AN EQUALITY TEST, NOT A PREFIX TEST, and that is the whole safety argument. The caller
// hands back the label the insert returned; `ownedHistoryLabel(history slot 7, label)` compares the
// history top's own text against it, field by field, including the entry's state and its flag word.
// So this operation is structurally incapable of reverting the user's edit or another lane's: it can
// only pop an entry whose label this bridge wrote, and the label contains the request id of the insert
// that wrote it. The shape test below only decides whether the string is EVEN A CANDIDATE -- it can
// never make a non-bridge entry match.
//
// VERIFICATION IS INDEPENDENT OF THE UNDO, and the reply says which half it is reporting. `history
// slot 5` returns whether the undo RAN, not whether the track is gone -- so the reply reports
// `undo_result`, whether the history top MOVED, whether the redo entry (slot 8) is now the entry that
// was undone, and it tells the caller to confirm the track's absence with an OUTSIDE read. Every
// comparison prints BOTH sides: this repository has already turned confirmed predictions into
// failures by comparing an absolute address with an RVA, and the fix for that is not care, it is
// printing the two values next to each other.
//
// WIRE: insert_midi_notes_undo:<percent-encoded label from the insert reply's undo_receipt>

// Is this a label `insertMidiNotes` built? `swprintf_s(label,L"Codex MIDI note insert %lu %llu",pid,id)`
// -- a fixed prefix, then two decimal numbers separated by one space, and nothing else. Checked
// character by character rather than by a prefix test, because a prefix test would also accept
// `Codex MIDI note insert <pid> <id> and something else`, i.e. a label this bridge never wrote.
static bool midiNoteUndoLabelShapeOk(const wchar_t* label){
    if(!label)return false;
    static const wchar_t* const prefix=L"Codex MIDI note insert ";
    const size_t prefixLength=wcslen(prefix);
    const size_t length=wcslen(label);
    if(length<=prefixLength||length>255)return false;
    if(wcsncmp(label,prefix,prefixLength))return false;
    bool seenSpace=false,seenDigitAfterSpace=false,seenNonZeroDigit=false;
    for(size_t index=prefixLength;index<length;++index){
        const wchar_t c=label[index];
        if(c==L' '){
            // Exactly ONE space, between the pid and the id. A second space would mean a field this
            // bridge does not write.
            if(seenSpace)return false;
            seenSpace=true;
            continue;
        }
        if(c<L'0'||c>L'9')return false;
        if(c!=L'0')seenNonZeroDigit=true;
        if(seenSpace)seenDigitAfterSpace=true;
    }
    return seenSpace&&seenDigitAfterSpace&&seenNonZeroDigit;
}

static void undoMidiNotesInsert(FILE* f,const char* argument){
    using Entry=void*(*)(void*);
    using Flag=bool(*)(void*);

    // Percent-decoded, because the mailbox reads ONE whitespace-delimited token and the label contains
    // spaces. `percentDecodeInPlace` is the bridge's own decoder (command_dispatch.inc), the same one
    // the receipt's encoder is paired with.
    static char buffer[512]={0};
    buffer[0]=0;
    if(argument&&*argument){
        if(strlen(argument)>=sizeof(buffer)){controlError(f,"undo_midi_notes_argument_too_long_refused_not_truncated");return;}   // build 46: was a silent truncation to a shorter, still-parsable request
        strncpy_s(buffer,sizeof(buffer),argument,_TRUNCATE);
        percentDecodeInPlace(buffer);
    }
    if(!buffer[0]){
        fputs("\"ok\":false,\"error\":\"label_required\","
              "\"why\":\"the label IS the attribution token. `insert_midi_notes:KEEP|...` returns it "
              "as undo_receipt.undo_label_percent_encoded; without it there is no way to tell this "
              "bridge's MIDI-note insertion from any other edit, and this operation will not "
              "guess.\"}",f);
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
    if(!midiNoteUndoLabelShapeOk(label)){
        fprintf(f,"\"ok\":false,\"error\":\"label_does_not_have_the_midi_note_insert_shape\","
                  "\"supplied\":\"%s\","
                  "\"expected_shape\":\"Codex MIDI note insert <pid> <id>\"}",buffer);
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
    // BOTH SIDES OF THE COMPARISON ARE PRINTED. `top_is_bridge_owned` alone would leave a reader
    // unable to tell "the label differs" from "there is no top at all".
    const bool owned=beforeTop&&ownedHistoryLabel(beforeTop,label);
    fprintf(f,"\"ok\":true,\"read_only\":false,"
              "\"scope\":\"midi_note_insert_undo\",\"project_touched\":true,"
              "\"method\":\"undo through the project's OWN history. Ownership is an EQUALITY test "
              "against the label the insert returned, so this can never revert an edit it did not "
              "make; then history slot 5; then the top is compared and the redo entry is read.\","
              "\"history_present\":true,\"history_inhibited\":false,"
              "\"supplied_label\":\"%ls\",\"history_top_before\":\"%llx\","
              "\"top_is_bridge_owned\":%s,",
            label,reinterpret_cast<unsigned long long>(beforeTop),owned?"true":"false");

    if(!owned){
        project->release();
        fputs("\"undo_performed\":false,"
              "\"refusal\":\"the current history top does not carry the supplied label, so it belongs "
              "to a different edit -- the user's, another lane's, or a different insertion of our "
              "own. Nothing was popped.\","
              "\"what_to_do\":\"a later edit has moved the history past this insertion. The host's own "
              "Edit|Undo would then revert THAT edit rather than this one, so this operation refuses "
              "instead of guessing; the entry can still be reached by undoing the later edits first, "
              "or by the user's own Undo from the host.\"}",f);
        return;
    }

    const bool called=bridge_edit::step<Flag>(history,5);
    void* afterTop=bridge_edit::top<Entry>(history);
    const bool moved=afterTop!=beforeTop;
    // Slot 8 is the redo entry: after a correct undo it should BE the entry that was undone. A second,
    // independent sign that the stack moved in the intended direction rather than sideways.
    void* redoEntry=bridge_edit::redo<Entry>(history);
    const bool redoIsTheUndoneEntry=redoEntry==beforeTop;

    fprintf(f,"\"undo_called\":true,\"undo_result\":%s,\"history_top_after\":\"%llx\","
              "\"history_top_moved\":%s,\"redo_entry\":\"%llx\","
              "\"redo_entry_is_the_undone_entry\":%s,"
              "\"comparison\":{\"history_top_before\":\"%llx\",\"history_top_after\":\"%llx\","
              "\"same_pointer\":%s,\"redo_entry\":\"%llx\",\"undone_entry\":\"%llx\","
              "\"same_pointer_redo_vs_undone\":%s},",
            called?"true":"false",reinterpret_cast<unsigned long long>(afterTop),
            moved?"true":"false",reinterpret_cast<unsigned long long>(redoEntry),
            redoIsTheUndoneEntry?"true":"false",
            reinterpret_cast<unsigned long long>(beforeTop),
            reinterpret_cast<unsigned long long>(afterTop),
            moved?"false":"true",
            reinterpret_cast<unsigned long long>(redoEntry),
            reinterpret_cast<unsigned long long>(beforeTop),
            redoIsTheUndoneEntry?"true":"false");
    if(called&&moved&&redoIsTheUndoneEntry){
        fputs("\"verdict\":\"the undo ran, the history top changed, and the redo entry is the entry "
              "that was undone. STILL CONFIRM THE TRACK IS GONE WITH AN OUTSIDE READ: this reply "
              "describes the history, not the project.\",",f);
    }else if(called&&moved){
        fputs("\"verdict\":\"the undo ran and the top moved, but the redo entry is NOT the undone "
              "entry. That can happen when the history groups entries, and it means the track's "
              "absence must be established by a read rather than inferred.\",",f);
    }else{
        fputs("\"verdict\":\"the undo did NOT move the history top. Either it refused or it was a "
              "no-op, so the track is most likely still present and this must not be reported as a "
              "successful removal.\",",f);
    }
    fputs("\"next_step\":\"confirm with an OUTSIDE read -- `list_tracks` for the generated track "
          "name, or `inspect_nested_project` for the generated name. A census taken inside this "
          "operation would measure the state the undo left rather than the state an independent "
          "reader sees.\"}",f);
    project->release();
}
