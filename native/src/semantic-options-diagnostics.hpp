#pragma once
#include <cstdio>
#include "semantic-list-options-readonly.hpp"
namespace semantic_cached_options {
// Append after existing options array; token fields are observations, never reusable handles.
inline void emitDiagnostics(FILE*f,const RouteOptions&r){
 fprintf(f,",\"item_diagnostic\":{\"stage\":\"%s\",\"menu_token\":\"%llx\",\"item_index\":%d,\"item_token\":\"%llx\",\"item_vtable_token\":\"%llx\",\"item_secondary_vtable_token\":\"%llx\",\"class_method_token\":\"%llx\",\"decoded_class_name\":",r.diagnosticStage,(unsigned long long)r.diagnosticMenu,r.diagnosticIndex,(unsigned long long)r.diagnosticItem,(unsigned long long)r.diagnosticItemVT,(unsigned long long)r.diagnosticItemSecondaryVT,(unsigned long long)r.diagnosticClassMethod);
 // classKey accepts printable ASCII; escape JSON quote/backslash, including partial failed names.
 fputc('"',f);for(unsigned char c:r.diagnosticClass){if(c=='"'||c=='\\')fputc('\\',f);fputc(c,f);}fputs("\",\"tokens_are_request_local_observations\":true}",f);
}
inline bool sameDiagnostics(const RouteOptions&a,const RouteOptions&b){return a.diagnosticMenu==b.diagnosticMenu&&a.diagnosticItem==b.diagnosticItem&&a.diagnosticItemVT==b.diagnosticItemVT&&a.diagnosticItemSecondaryVT==b.diagnosticItemSecondaryVT&&a.diagnosticClassMethod==b.diagnosticClassMethod&&a.diagnosticClass==b.diagnosticClass&&a.diagnosticIndex==b.diagnosticIndex&&!strcmp(a.diagnosticStage,b.diagnosticStage);}
}
