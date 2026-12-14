#pragma once
#include "semantic-binding-model.hpp"
namespace piano_named {
struct Key{const char*name,*native,*owner,*units,*scope,*effect,*manual;bool writable=false,volatileValue=false;};
static const Key keys[]={
 {"insert_velocity","insertVelocity","unit","MIDI_velocity_1_to127","shared_MIDI_editor_defaults","Velocity for subsequently inserted notes; existing notes unchanged","F0215",true},
 {"audition_edits","editFeedback","unit","boolean","shared_MIDI_editor_preferences","Audition feedback on MIDI editing; does not itself edit notes","F0228",true},
 {"show_controller_lanes","showControllerLanes","unit","boolean","current_editor_unit","Controller lane display visibility only","F0238",true},
 {"auto_select_controllers","autoSelectControllers","unit","boolean","current_editor_unit","Controller selection follows note selection; native observer may update current controller selection","F0250",true},
 {"step_record_pitch","pitchFilter","unit","boolean_native_filter_polarity_unverified","shared_MIDI_editor_input_preferences","Input capture pitch filter; UI on/off polarity awaits host verification","F0237"},
 {"step_record_velocity","onVeloFilter","unit","boolean_native_filter_polarity_unverified","shared_MIDI_editor_input_preferences","Input capture note-on velocity filter","F0237"},
 {"step_record_release_velocity","offVeloFilter","unit","boolean_native_filter_polarity_unverified","shared_MIDI_editor_input_preferences","Input capture note-off velocity filter","F0237"},
 {"keep_selected_note","lockSelectedNote","unit","boolean_native_policy_unverified","shared_MIDI_editor_input_preferences","Input behavior; native key alone does not prove manual Keep Existing Notes equivalence","F0237"},
 {"move_insert","moveInsert","unit","boolean","shared_MIDI_editor_input_preferences","Only affects later Step Input insert behavior","F0237"},
 {"length_quantize_link","lengthSnap","unit","native_enum_unmapped","shared_MIDI_editor_defaults","Length Quantize/Quantize linkage; not Apply Quantize","F0236"},
 {"step_input","stepInput","unit","boolean","current_editor_unit","Arms input capture; incoming MIDI could create notes; this adapter reads only","F0237"},
 {"step_input_suspended","stepSuspended","unit","boolean","current_editor_unit","Derived input suspension state","F0237",false,true},
 {"midi_input_suspended","midiInSuspended","unit","boolean","current_editor_unit","Derived MIDI input suspension state","F0237",false,true},
 {"grid_type_menu","editorGridTypeMenu","unit","native_enum_unmapped","current_editor_unit","Grid type menu model; not an event editing action","F0235"},
 {"note_color","midiColor","unit","native_enum_unmapped","current_editor_unit","Note color presentation mode","F0238"},
 {"chord_display","chordDisplay","unit","native_enum_unmapped","current_editor_unit","Chord recognition display; does not create chord events","F0241"},
 {"display_transpose","displayTranspose","unit","native_integer_units_unverified","shared_display_preference","Display transpose observation; no musical transpose claim","F0250"},
 {"show_part_borders","showPartBorders","owner","boolean","current_MTime_editor","Show Part border presentation only","F0238",true},
 {"edit_context_mode","editContextMode","owner","native_enum_unmapped","current_MTime_editor","Controls editable Part context; active/edited/all mapping must be verified","F0228"},
 {"active_track_name","activeTrackName","owner","text","current_MTime_editor","Derived current track label; no rename through this adapter","F0081",false,true},
 {"solo_editor","soloButton","owner","boolean","editor_and_playback","Solo may require editor focus and affects playback; read only here","F0227"},
 {"solo_suspended","soloSuspended","owner","boolean","editor_and_playback","Derived Solo suspension state","F0227",false,true},
 {"solo_editor_mode","soloButtonMode","owner","native_enum_unmapped","current_MTime_editor","Solo Editor policy enumeration","F0227"},
 {"independent_loop","loopButton","owner","native_value_semantics_unverified","editor_and_playback","Independent track loop conflicts with linked timeline settings; read only","F0228"},
 {"local_loop_left","localLoopLeft","owner","native_time_units_unverified","current_MTime_editor","Independent editor loop left boundary","F0228",false,true},
 {"local_loop_right","localLoopRight","owner","native_time_units_unverified","current_MTime_editor","Independent editor loop right boundary","F0228",false,true},
};
static constexpr unsigned count=sizeof(keys)/sizeof(keys[0]);
inline int index(const char*key){for(unsigned i=0;i<count;++i)if(!strcmp(key,keys[i].name))return(int)i;return-1;}
struct Frame{semantic_binding::Descriptor rows[count];bool complete=false;};
inline bool sameDescriptor(const semantic_binding::Descriptor&a,const semantic_binding::Descriptor&b,bool value){return a.binding==b.binding&&a.vtable==b.vtable&&a.type==b.type&&a.id==b.id&&!strcmp(a.key,b.key)&&a.valueKnown==b.valueKnown&&a.rangeKnown==b.rangeKnown&&(!a.rangeKnown||(a.minimum==b.minimum&&a.maximum==b.maximum))&&(!value||!a.valueKnown||a.integer==b.integer);}
inline bool same(const Frame&a,const Frame&b,int except=-1){if(!a.complete||!b.complete)return false;for(unsigned i=0;i<count;++i)if(!sameDescriptor(a.rows[i],b.rows[i],(int)i!=except&&!keys[i].volatileValue))return false;return true;}
inline bool writable(unsigned i,const semantic_binding::Descriptor&d,int32_t value){return i<count&&keys[i].writable&&!d.derivedReadOnly&&d.binding&&d.valueKnown&&d.rangeKnown&&!d.error&&(d.type==semantic_binding::Type::Bool||d.type==semantic_binding::Type::Integer)&&value>=d.minimum&&value<=d.maximum&&((i==0&&d.type==semantic_binding::Type::Integer&&value>=1&&value<=127)||(i!=0&&d.type==semantic_binding::Type::Bool&&value>=0&&value<=1));}
}
