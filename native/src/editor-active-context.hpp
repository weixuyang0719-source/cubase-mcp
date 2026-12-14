#pragma once
#include "editor-unit-selection-views.hpp"
struct EditorActivePartContext{
 uintptr_t context=0,partPrimary=0,partId=0,view=0;int currentIndex=-1,requestedIndex=-1,editContextModeRaw=0;
 bool complete=false,requestedIsCurrent=false,viewModeRawAvailable=false;const char*error=nullptr;
};
// Caller must independently fresh-resolve partId in the current project. This
// helper reads typed native current-context identity, never selection or focus.
template<class Read>static bool readEditorActivePartContext(uintptr_t image,uintptr_t unit,uintptr_t mtime,uintptr_t view,uintptr_t requestedPrimary,Read read,EditorActivePartContext&out){
 out={};auto fail=[&](const char*s){out.error=s;return false;};EditorUnitSelectionViews graph;if(!readEditorUnitSelectionViews(image,unit,mtime,read,graph))return fail(graph.error);out.currentIndex=graph.contextIndex;out.view=view;
 bool owned=false;uintptr_t viewVt=0;for(int i=0;i<graph.views.count;++i)if(graph.views.rows[i].object==view){owned=true;viewVt=graph.views.rows[i].vtable;}if(!owned)return fail("explicit_view_not_in_unit");
 if(!graph.contexts.count)return fail("editor_has_no_part_context");if(out.currentIndex<0||out.currentIndex>=graph.contexts.count)return fail("current_part_context_index_invalid");
 std::vector<uintptr_t> held(graph.contexts.count>0?(size_t)graph.contexts.count:0,0);   /* build 46: was held[128] */
 for(int i=0;i<graph.contexts.count;++i){auto&c=graph.contexts.rows[i];if(c.vtable!=image+0x61d4d78||!read(c.object+0x28,&held[i],8)||!held[i]||held[i]>UINTPTR_MAX-0x20)return fail("unsupported_exact_part_context");uintptr_t a=0,b=0;if(!read(held[i],&a,8)||a!=image+0x5f3f960||!read(held[i]+0x20,&b,8)||b!=image+0x5f3fd10)return fail("part_context_held_primary_generic_role_mismatch");if(held[i]==requestedPrimary){if(out.requestedIndex!=-1)return fail("requested_part_context_ambiguous");out.requestedIndex=i;}}
 if(out.requestedIndex<0)return fail("requested_part_not_unit_member");out.context=graph.contexts.rows[out.currentIndex].object;out.partPrimary=held[out.currentIndex];out.partId=out.partPrimary+0x20;out.requestedIsCurrent=out.currentIndex==out.requestedIndex;
 // 3739363..37393d1 propagates editContextMode to exact MTime child+188.
 // Raw value is observation only: do not guess its menu enum or scope membership.
 if(viewVt==image+0x5f192b0||viewVt==image+0x5eecdb0)out.viewModeRawAvailable=read(view+0x188,&out.editContextModeRaw,4);
 EditorUnitSelectionViews again;if(!readEditorUnitSelectionViews(image,unit,mtime,read,again)||again.contextIndex!=graph.contextIndex||again.contexts.count!=graph.contexts.count||again.views.count!=graph.views.count)return fail("active_context_graph_changed");
 for(int i=0;i<graph.contexts.count;++i){uintptr_t h=0;if(again.contexts.rows[i].object!=graph.contexts.rows[i].object||again.contexts.rows[i].vtable!=graph.contexts.rows[i].vtable||!read(graph.contexts.rows[i].object+0x28,&h,8)||h!=held[i])return fail("active_part_context_changed");}
 for(int i=0;i<graph.views.count;++i)if(again.views.rows[i].object!=graph.views.rows[i].object||again.views.rows[i].vtable!=graph.views.rows[i].vtable)return fail("active_context_views_changed");
 if(out.viewModeRawAvailable){int mode=0;if(!read(view+0x188,&mode,4)||mode!=out.editContextModeRaw)return fail("edit_context_mode_changed");}out.complete=true;return true;
}
struct EditorWindowFocusFacts{bool available=false,foregroundWindowFamily=false,keyboardFocusInsideWindow=false;uintptr_t hwnd=0,foreground=0,focus=0;};
// OS window ancestry is a separate fact. Even true does not prove which Cubase
// self-drawn editor zone/view has command focus.
static EditorWindowFocusFacts editorWindowFocusFacts(uintptr_t hwnd,uintptr_t foreground,uintptr_t focus,bool foregroundSameFamily,bool focusInside,bool available){EditorWindowFocusFacts r;r.available=available;r.hwnd=hwnd;r.foreground=foreground;r.focus=focus;r.foregroundWindowFamily=available&&foregroundSameFamily;r.keyboardFocusInsideWindow=available&&focusInside;return r;}
