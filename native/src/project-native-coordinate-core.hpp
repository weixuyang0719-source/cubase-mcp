#pragma once
#include <vector>
#include <string>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cctype>
#include "bridge-collection-ceiling.hpp"
namespace project_native_coordinates {
// Bridge query budget, not a claim about Cubase timeline limits.
static constexpr double maximumNativeMagnitude=1000000000.0;
// Build 46: a value is native (plain number), seconds (s<seconds>) or bars/beats (b<bar>.<beat>[.<tick>], 1-based bar
// and beat, tick in 1/480 quarter). `values` holds the native number for native inputs (and is resolved for the
// others by the operation, through the project's own mapper / signature list).
enum class InputKind {Native,Seconds,BarsBeats};
struct Input {InputKind kind=InputKind::Native;double number=0;long long bar=0,beat=0,tick=0;};
struct Request {unsigned pid=0;unsigned long long root=0;std::vector<double> values;std::vector<Input> inputs;};
static bool parseBarsBeats(const char*p,const char*end,Input&in){
 long long part[3]={0,0,0};int k=0;const char*c=p;
 while(c<end&&k<3){if(*c<'0'||*c>'9')return false;long long v=0;int digits=0;while(c<end&&*c>='0'&&*c<='9'){if(++digits>12)return false;v=v*10+(*c-'0');++c;}part[k++]=v;if(c<end){if(*c!='.')return false;++c;if(c==end)return false;}}
 if(c!=end||k<2)return false;in.kind=InputKind::BarsBeats;in.bar=part[0];in.beat=part[1];in.tick=part[2];return in.bar>=1&&in.beat>=1;
}
static bool parse(const char*arg,Request&r){
 if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes)return false;int used=0;   // build 46: was 6000 bytes
 if(sscanf(arg,"expected_pid=%u:expected_root=%llx:values=%n",&r.pid,&r.root,&used)!=2||!used||!r.pid||!r.root)return false;
 char prefix[160];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:values=",r.pid,r.root);
 if(strncmp(arg,prefix,strlen(prefix)))return false;
 const char*p=arg+used;if(!*p)return false;
 while(*p){if(r.inputs.size()>=bridge_ceiling::kRequestItems)return false;   // build 46: was 64 values
  const char*comma=strchr(p,',');const char*stop=comma?comma:p+strlen(p);if(stop==p)return false;Input in;
  if(*p=='b'){if(!parseBarsBeats(p+1,stop,in))return false;}
  else{const bool sec=*p=='s';const char*q=sec?p+1:p;if(*q=='+'||isspace((unsigned char)*q))return false;char*end=nullptr;double n=strtod(q,&end);if(end==q||end!=stop||!std::isfinite(n)||std::fabs(n)>maximumNativeMagnitude)return false;in.kind=sec?InputKind::Seconds:InputKind::Native;in.number=n;}
  r.inputs.push_back(in);r.values.push_back(in.kind==InputKind::Native?in.number:0.0);if(!comma)break;p=comma+1;if(!*p)return false;}
 return !r.inputs.empty();
}
struct Row {bool ok=false;double native=0,seconds=0,back=0,delta=0;};
template<class Forward,class Inverse>static Row query(double native,Forward forward,Inverse inverse){
 Row r;r.native=native;if(!std::isfinite(native)||std::fabs(native)>maximumNativeMagnitude)return r;
 r.seconds=forward(native);if(!std::isfinite(r.seconds))return r;
 r.back=inverse(r.seconds);r.delta=r.back-r.native;r.ok=std::isfinite(r.back)&&std::isfinite(r.delta);return r;
}
static bool same(const Row&a,const Row&b){return a.ok&&b.ok&&a.native==b.native&&a.seconds==b.seconds&&a.back==b.back&&a.delta==b.delta;}
}
