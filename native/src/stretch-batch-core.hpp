#pragma once
#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
namespace stretch_batch_request {
struct Target{uintptr_t id=0;std::string path;bool left=false;double boundary=0,start=0,end=0;};
struct Request{unsigned pid=0;uintptr_t root=0;std::vector<Target>targets;};
static bool parse(const char*arg,Request&r){
 if(!arg||strlen(arg)>4096||strpbrk(arg," \t\r\n"))return false;unsigned long long root=0;int used=0;
 if(sscanf(arg,"expected_pid=%u:expected_root=%llx:parts=%n",&r.pid,&root,&used)!=2||!used||!r.pid||!root)return false;r.root=(uintptr_t)root;
 char prefix[128];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:parts=",r.pid,root);if(strncmp(arg,prefix,strlen(prefix)))return false;
 std::string body=arg+used;size_t at=0;
 while(at<body.size()){
  auto end=body.find(';',at);if(end==std::string::npos)end=body.size();auto item=body.substr(at,end-at);std::vector<std::string>fields;size_t pos=0;
  while(pos<=item.size()){auto sep=item.find(',',pos);if(sep==std::string::npos)sep=item.size();fields.push_back(item.substr(pos,sep-pos));if(sep==item.size())break;pos=sep+1;}
  if(fields.size()!=6||r.targets.size()>=8||(fields[2]!="left"&&fields[2]!="right"))return false;Target t;t.path=fields[0];t.left=fields[2]=="left";
  if(t.path.empty()||fields[1].empty()||fields[1].size()>16)return false;
  for(char c:fields[1])if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
  t.id=(uintptr_t)strtoull(fields[1].c_str(),nullptr,16);char id[32];snprintf(id,sizeof(id),"%llx",(unsigned long long)t.id);if(!t.id||fields[1]!=id)return false;
  size_t p=0,depth=0;while(p<t.path.size()){auto dot=t.path.find('.',p);if(dot==std::string::npos)dot=t.path.size();auto n=t.path.substr(p,dot-p);if(n.empty()||n.size()>3||++depth>8)return false;for(char c:n)if(c<'0'||c>'9')return false;unsigned v=(unsigned)strtoul(n.c_str(),nullptr,10);char canonical[16];snprintf(canonical,sizeof(canonical),"%u",v);if(v>511||n!=canonical)return false;p=dot+1;if(dot+1==t.path.size())return false;}
  if(depth<2)return false;
  double*values[]={&t.boundary,&t.start,&t.end};for(int i=0;i<3;++i){char*tail=nullptr;*values[i]=strtod(fields[i+3].c_str(),&tail);char scalar[64];snprintf(scalar,sizeof(scalar),"%.17g",*values[i]);if(fields[i+3].empty()||!tail||*tail||!std::isfinite(*values[i])||*values[i]<0||*values[i]>1000000||fields[i+3]!=scalar)return false;}
  if(t.start>=t.end||(t.left?(t.boundary>=t.end||t.boundary==t.start):(t.boundary<=t.start||t.boundary==t.end)))return false;
  for(auto&old:r.targets)if(old.id==t.id||old.path==t.path)return false;r.targets.push_back(t);
  if(end==body.size())break;at=end+1;if(at==body.size())return false;
 }
 return r.targets.size()>=2;
}
}
