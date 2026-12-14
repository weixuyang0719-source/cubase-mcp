#pragma once
#include <cstdint>
struct AutomationWideKeyResultV7{int key=-1;bool matched=false,duplicate=false;};
template<class ReadUnit>static bool automationWideSymbolCoreV7(const uint16_t*value,const char*ascii,ReadUnit read){if(!value||!ascii)return false;for(unsigned i=0;i<128;++i){uint16_t unit=0;if(!read(value+i,unit)||unit!=(unsigned char)ascii[i])return false;if(!ascii[i])return true;}return false;}
template<class Reader>static AutomationWideKeyResultV7 automationFindWideKeyCoreV7(Reader&reader,const char*symbol){AutomationWideKeyResultV7 out;int count=reader.count();if(count<0||count>4096)return out;for(int i=0;i<count;++i){int key=reader.key(i);if(key<0)continue;if(!reader.matches(reader.name(key),symbol))continue;if(out.matched){out.matched=false;out.duplicate=true;return out;}out.matched=true;out.key=key;}return out;}
