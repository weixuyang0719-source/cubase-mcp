#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
namespace import_options_cancel {
struct Request{unsigned pid=0;uintptr_t root=0,hwnd=0;};
static bool parse(const char*s,Request&r){r={};if(!s||strlen(s)>160)return false;unsigned long long root=0,hwnd=0;int n=0;if(sscanf(s,"expected_pid=%u:expected_active_root=%llx:hwnd=%llx%n",&r.pid,&root,&hwnd,&n)!=3||s[n]||!r.pid||!root||!hwnd)return false;r.root=(uintptr_t)root;r.hwnd=(uintptr_t)hwnd;char canonical[192];snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_active_root=%llx:hwnd=%llx",r.pid,root,hwnd);return !strcmp(s,canonical);}
}
