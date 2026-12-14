#pragma once
#include "import-options-cancel-request.hpp"
#include "import-options-values.hpp"
namespace import_options_accept {
struct Parsed{import_options_cancel::Request context;import_options_values::Values target;bool restore=false;};
static bool parse(const char*s,Parsed&r,bool accept){r={};if(!s||strlen(s)>320)return false;unsigned long long root=0,hwnd=0;unsigned restore=0;int n=0;const char*fmt=accept?"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:copy_to_pool=%d:conform_rate=%d:conform_format_size=%d%n":"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:copy_to_pool=%d:conform_rate=%d:conform_format_size=%d:restore=%u%n";int count=accept?sscanf(s,fmt,&r.context.pid,&root,&hwnd,&r.target.copy,&r.target.rate,&r.target.format,&n):sscanf(s,fmt,&r.context.pid,&root,&hwnd,&r.target.copy,&r.target.rate,&r.target.format,&restore,&n);if(count!=(accept?6:7)||s[n]||!r.context.pid||!root||!hwnd||restore>1||!import_options_values::valid(r.target))return false;r.context.root=root;r.context.hwnd=hwnd;r.restore=restore!=0;char out[384];int len=snprintf(out,sizeof(out),"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:copy_to_pool=%d:conform_rate=%d:conform_format_size=%d",r.context.pid,root,hwnd,r.target.copy,r.target.rate,r.target.format);if(!accept)snprintf(out+len,sizeof(out)-len,":restore=%u",restore);return !strcmp(s,out);}
}
