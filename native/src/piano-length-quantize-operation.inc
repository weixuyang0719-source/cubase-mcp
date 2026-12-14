#include "piano-length-snap-read.hpp"
#include "piano-parameter-lifecycle.hpp"
#include "piano-length-quantize-pins.hpp"
namespace piano_length_quantize {
static constexpr uintptr_t lengthSnapSecondary=0x5f438b8;
struct State{piano_named::Frame frame;semantic_binding::Descriptor binding;piano_length_snap_read::State backing;int value=0;wchar_t text[128]{};bool complete=false;};
static bool same(const State&a,const State&b){return a.complete&&b.complete&&piano_named::same(a.frame,b.frame)&&piano_length_snap_read::same(a.backing,b.backing)&&a.value==b.value&&!wcscmp(a.text,b.text);}
static bool matchingIdentity(const State&a,const State&b){return a.complete&&b.complete&&piano_named::same(a.frame,b.frame,piano_named::index("length_quantize_link"))&&a.binding.binding==b.binding.binding&&a.binding.vtable==b.binding.vtable&&a.backing.model==b.backing.model&&a.backing.modelVT==b.backing.modelVT;}
static bool capture(piano_named_native::Context&c,State&s){
 s={};int i=piano_named::index("length_quantize_link");if(i<0||!profile(c.b)||!c.capture(s.frame))return false;s.binding=s.frame.rows[i];
 if(s.binding.vtable!=c.b+0x5f43680||!s.binding.valueKnown||s.binding.error||!s.binding.rangeKnown||s.binding.minimum!=0||s.binding.maximum!=24||s.binding.integer<0||s.binding.integer>24)return false;
 s.value=s.binding.integer;s.backing=piano_length_snap_read::capture(c.b,s.binding.binding,nativeWindowContextRead);if(!s.backing.available)return false;
 uintptr_t secondary=0,fn=0;if(!nativeWindowContextRead(s.binding.binding+0x10,&secondary,8)||secondary!=c.b+lengthSnapSecondary||!nativeWindowContextRead(secondary+0x18,&fn,8)||fn!=c.b+0x455a5f0||!nativeWindowContextRead(s.binding.vtable+0x208,&fn,8)||fn!=c.b+0x1bf8740)return false;
 using Get=void(*)(void*,wchar_t*);((Get)(c.b+0x455a5f0))((void*)(s.binding.binding+0x10),s.text);unsigned n=0;while(n<128&&s.text[n])++n;if(n>=127)return false;
 piano_named::Frame after;if(!c.capture(after)||!piano_named::same(s.frame,after))return false;auto z=piano_length_snap_read::capture(c.b,s.binding.binding,nativeWindowContextRead);s.complete=piano_length_snap_read::same(s.backing,z)&&c.fresh();return s.complete;
}
// Semantic enum is derived from the original formatter (raw-1)/8 and %8,
// original parser literal branches and original observer->model setter; no raw write.
static int encode(const char*mode,unsigned denominator,const char*variant){
 if(!strcmp(mode,"linked_to_quantize"))return denominator==0&&!strcmp(variant,"none")?0:-1;
 if(strcmp(mode,"note_value"))return-1;int exponent=-1;for(int i=0;i<8;++i)if(denominator==(1u<<i))exponent=i;
 int group=!strcmp(variant,"straight")?0:!strcmp(variant,"triplet")?1:!strcmp(variant,"dotted")?2:-1;return exponent>=0&&group>=0?1+exponent+8*group:-1;
}
static void emit(FILE*f,const State&s){if(!s.complete){fputs("null",f);return;}char display[512]{};bool text=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.text,-1,display,sizeof(display),nullptr,nullptr)>0;
 fprintf(f,"{\"cached_integer\":%d,\"backing_model_raw_word\":%u,\"cached_matches_backing\":%s,\"binding_token\":\"%llx\",\"backing_model_token\":\"%llx\",\"display_text\":",s.value,unsigned(s.backing.raw),s.value==s.backing.raw?"true":"false",(unsigned long long)s.binding.binding,(unsigned long long)s.backing.model);if(text)jsonString(f,display);else fputs("null",f);
 fputs(",\"mode\":",f);jsonString(f,s.value==0?"linked_to_quantize":"note_value");fputs(",\"denominator\":",f);if(s.value>0&&s.value<=24)fprintf(f,"%u",1u<<((s.value-1)%8));else fputs("null",f);
 fputs(",\"variant\":",f);jsonString(f,s.value==0?"none":s.value<=8?"straight":s.value<=16?"triplet":"dotted");fputs(",\"unit\":\"whole_note_denominator_and_native_triplet_or_dotted_variant\",\"backing_and_cached_roles_reported_separately\":true}",f);
}
static std::string token(const piano_named_native::Context&c,const State&s){char out[240]{};sprintf_s(out,"%u-%llx-%llx-%llx-%llx-%llx-%llx-%llx-%d-%u",c.pid,(unsigned long long)c.root,(unsigned long long)c.part.event,(unsigned long long)c.request.view,(unsigned long long)c.source.mtime,(unsigned long long)c.source.unit,(unsigned long long)s.binding.binding,(unsigned long long)s.backing.model,s.value,unsigned(s.backing.raw));return out;}
static void operation(FILE*f,unsigned long long request,const char*arg,bool write){
 piano_named_native::Context c;unsigned long long root=0;char expected[240]{},mode[32]{},variant[16]{},policy[24]{};unsigned denominator=0;int n=0;
 int fields=write?sscanf(arg,"expected_pid=%u:expected_active_root=%llx:expected_state=%239[0-9a-f-]:mode=%31[a-z_]:denominator=%u:variant=%15[a-z]:policy=%23[a-z_]:%n",&c.pid,&root,expected,mode,&denominator,variant,policy,&n):sscanf(arg,"expected_pid=%u:expected_active_root=%llx:%n",&c.pid,&root,&n);
 if(fields!=(write?7:2)||!n||!root||!parseFormalEditorSelectionRequest(arg+n,false,c.request)||c.request.scope!=FormalSelectionScope::ExplicitPart||(write&&strcmp(policy,"keep")&&strcmp(policy,"roundtrip_restore"))){controlError(f,"explicit_LengthQuantize_context_and_policy_required");return;}c.root=(uintptr_t)root;
 int target=write?encode(mode,denominator,variant):0;if(write&&target<0){controlError(f,"LengthQuantize_semantic_note_value_invalid_no_set");return;}
 if(!c.acquire()){c.emitAcquisitionError(f);return;}State before,again,accepted,final;if(!capture(c,before)||!capture(c,again)||!same(before,again)){controlError(f,"LengthQuantize_original_model_display_or_context_unavailable");return;}
 if(write&&(token(c,before)!=expected||before.value!=before.backing.raw)){controlError(f,"LengthQuantize_expected_state_or_cached_backing_mismatch_no_set");return;}
 auto set=[&](int value){uintptr_t secondary=0,fn=0;if(!c.fresh()||!nativeWindowContextRead(before.binding.binding+0x10,&secondary,8)||secondary!=c.b+lengthSnapSecondary||!nativeWindowContextRead(secondary+0x30,&fn,8)||fn!=c.b+0x45595f0||!nativeWindowContextRead(before.binding.vtable+0xd8,&fn,8)||fn!=c.b+0x1bf86c0)return false;using Set=void(*)(void*,int32_t);((Set)(c.b+0x45595f0))((void*)(before.binding.binding+0x10),value);return true;};
 auto journal=[&](const char*phase,const State&s){wchar_t path[1024]{};swprintf_s(path,L"%lspiano-length-quantize-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");if(!j)return false;fprintf(j,"{\"request\":%llu,\"phase\":\"%s\",\"state\":",request,phase);emit(j,s);fputs("}\n",j);bool ok=pluginJournalCommit(j,ferror(j)?-1:0);fclose(j);return ok;};
 piano_parameter_lifecycle::Result result;accepted=final=before;
 if(write){result=piano_parameter_lifecycle::run(before,target,!strcmp(policy,"roundtrip_restore"),[&](State&s){return capture(c,s);},same,[&](const State&s,int value){return matchingIdentity(before,s)&&s.value==value&&s.backing.raw==value;},set,journal,accepted,final);}else result.ok=true;
 fprintf(f,"\"ok\":%s,\"read_only_project\":%s,\"native_setter_attempted\":%s,\"native_restore_attempted\":%s,\"accepted_state_verified\":%s,\"exact_parameter_state_restored\":%s,\"set_submissions\":%u,\"restore_submissions\":%u,\"state_token\":",result.ok?"true":"false",write?"false":"true",result.setAttempted?"true":"false",result.restoreAttempted?"true":"false",result.accepted?"true":"false",result.restored?"true":"false",unsigned(result.setAttempted),unsigned(result.restoreAttempted));if(result.ok)jsonString(f,token(c,final).c_str());else fputs("null",f);fputs(",\"before\":",f);emit(f,before);fputs(",\"accepted\":",f);emit(f,accepted);fputs(",\"final\":",f);emit(f,final);
 fputs(",\"named_parameters_final\":",f);piano_named_native::emitFrame(f,c.b,final.frame);
 fputs(",\"effect_scope\":\"native_Piano_LengthQuantize_setting_and_owned_backing_model\",\"scope\":\"shared_MIDI_editor_defaults\",\"native_formal_observer_setter_path_verified\":true,\"native_ushort_direct_write\":false,\"music_or_history_action_called\":false,\"native_undo_called\":false,\"automatic_retry\":false,\"cross_request_receipt_created\":false,\"GUI_Snap_or_quantize_execution_model_explicitly_set\":false,\"final_is_last_confirmed_not_unobserved_submission\":true,\"complete_Inspector_coverage\":false,\"persistence_verified\":false,\"error\":",f);jsonString(f,result.error);fputc('}',f);
}
}
