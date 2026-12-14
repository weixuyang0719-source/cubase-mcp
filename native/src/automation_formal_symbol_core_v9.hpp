#pragma once
#include <cstring>
struct AutomationSymbolResultV9{int key=-1;bool matched=false,duplicate=false;};
static const char*automationExportToOwnerSymbolV9(const char*formal){return formal&&!strcmp(formal,"Volume")?"volume":nullptr;}
template<class Reader>static AutomationSymbolResultV9 automationFindFormalSymbolCoreV9(Reader&reader,const char*formal){
 AutomationSymbolResultV9 out;const char*expected=automationExportToOwnerSymbolV9(formal);if(!expected)return out;
 int count=reader.count();if(count<0||count>4096)return out;
 for(int i=0;i<count;++i){int key=reader.key(i);if(key<0)continue;char symbol[128]={};if(!reader.symbol(key,symbol,sizeof(symbol))||strcmp(symbol,expected))continue;
  if(out.matched){out.matched=false;out.duplicate=true;return out;}out.key=key;out.matched=true;
 }return out;
}
