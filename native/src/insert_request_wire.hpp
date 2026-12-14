#pragma once
#include "bridge-collection-ceiling.hpp"
#include <string>
#include <vector>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include "insert_transaction_core.hpp"
static std::vector<std::string> epiSplit(const std::string&s,char delimiter){std::vector<std::string>v;size_t at=0;for(;;){size_t end=s.find(delimiter,at);v.push_back(s.substr(at,end==s.npos?s.npos:end-at));if(end==s.npos)return v;at=end+1;}}
static bool epiInt(const std::string&s,int&out){if(s.empty()||s[0]=='+'||s[0]=='-')return false;char*end=nullptr;errno=0;long x=strtol(s.c_str(),&end,10);if(errno||*end||x<0||x>=(long)bridge_ceiling::kChildrenPerNode)return false;for(char c:s)if(c<'0'||c>'9')return false;out=(int)x;return true;}
static bool epiDouble(const std::string&s,double&out){if(s.empty())return false;for(char c:s)if(!((c>='0'&&c<='9')||c=='e'||c=='E'||c=='+'||c=='-'||c=='.'))return false;char*end=nullptr;errno=0;out=strtod(s.c_str(),&end);return !errno&&end!=s.c_str()&&!*end&&std::isfinite(out);}
static const char* parseExistingPartInsertWire(const char*argument,ExistingPartInsertRequest&r){
 r=ExistingPartInsertRequest{};
 /*build 47 (item c): was >7000; the parser is std::string-only and rows grow, so one request carries a whole lane (dynamic wire)*/if(!argument||strlen(argument)>=bridge_ceiling::kWireBytes)return "missing_or_large_insert_wire";std::string text(argument);const std::string path="part_path=",events=":events=";
 if(text.compare(0,path.size(),path))return "explicit_part_path_required";size_t split=text.find(events);if(split==text.npos||text.find(':',split+events.size())!=text.npos)return "invalid_insert_wire_sections";
 std::string selector=text.substr(path.size(),split-path.size());
 const std::string observation=":expected_observation_sha256=";size_t observationAt=selector.find(observation);
 if(observationAt!=selector.npos){auto digest=selector.substr(observationAt+observation.size());if(digest.size()!=64)return "invalid_expected_observation_sha256";for(char c:digest)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return "invalid_expected_observation_sha256";memcpy(r.expectedObservation,digest.data(),64);selector.resize(observationAt);}
 size_t idAt=selector.find(":part_id=");if(idAt!=selector.npos){auto id=selector.substr(idAt+9);if(id.empty()||id.size()>16)return "invalid_insert_part_id";for(char c:id){unsigned d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:16;if(d>15||r.partId>(UINTPTR_MAX-d)/16)return "invalid_insert_part_id";r.partId=r.partId*16+d;}if(!r.partId)return "invalid_insert_part_id";selector.resize(idAt);}auto p=epiSplit(selector,'.');if(p.empty()||p.size()>bridge_ceiling::kNestingDepth)return "invalid_part_path";/*R45 (build 45): was 8*/r.pathCount=(int)p.size();for(int i=0;i<r.pathCount;++i)if(!epiInt(p[i],r.path[i]))return "invalid_part_path";
 auto rows=epiSplit(text.substr(split+events.size()),';');if(rows.empty()||rows.size()>size_t(bridge_ceiling::kRequestItems))return "insert_count_out_of_range";r.count=(int)rows.size();r.events.resize(rows.size());
 for(int i=0;i<r.count;++i){auto fields=epiSplit(rows[i],',');auto&s=r.events[i];s.kind=fields[0]=="note"?1:fields[0]=="cc"?2:0;
  if(!s.kind||(s.kind==1?(fields.size()!=5u&&fields.size()!=6u):fields.size()!=4u))return "note_or_point_cc_wire_required";
  if(!epiInt(fields[1],s.number)||!epiInt(fields[2],s.value)||!epiDouble(fields[3],s.start)||(s.kind==1&&!epiDouble(fields[4],s.duration)))return "invalid_insert_event_field";
  if(s.kind==1&&fields.size()==6&&(!epiInt(fields[5],s.key)||s.key>15))return "insert_channel_out_of_range";
 }
 if(r.expectedObservation[0]){if(!r.partId)return "qualified_Note_Part_identity_required";for(int i=0;i<r.count;++i)if(r.events[i].kind!=1)return "qualified_musical_observation_is_Note_only";}
 return validateExistingPartInsertRequest(r);
}
static bool epiUnsigned64(const std::string&s,uint64_t&out){if(s.empty()||s.size()>20)return false;for(char c:s)if(c<'0'||c>'9')return false;errno=0;char*end=nullptr;out=strtoull(s.c_str(),&end,10);return !errno&&end!=s.c_str()&&!*end&&out>0;}
static bool parseExistingPartReceiptWire(const char*argument,uint64_t&receipt,uint32_t&pid){
 if(!argument||strlen(argument)>100)return false;std::string s(argument);const std::string prefix="receipt_id=",separator=":expected_pid=";
 if(s.compare(0,prefix.size(),prefix))return false;size_t at=s.find(separator);if(at==s.npos)return false;uint64_t process=0;
 if(!epiUnsigned64(s.substr(prefix.size(),at-prefix.size()),receipt)||!epiUnsigned64(s.substr(at+separator.size()),process)||process>0xffffffffULL)return false;pid=(uint32_t)process;return true;
}
