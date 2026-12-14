#pragma once
#include <cstdio>
#include <string>
namespace project_read_batch {
// A batch carries complete nested JSON documents, unlike bounded UI name strings.
// Preserve UTF-8 bytes; escape JSON syntax/control bytes over the full byte length.
static bool writeCompleteJsonString(FILE* f,const std::string& text){
 if(!f||fputc('"',f)==EOF)return false;
 static const char hex[]="0123456789abcdef";
 for(unsigned char c:text){
  if(c=='"'||c=='\\'){if(fputc('\\',f)==EOF||fputc(c,f)==EOF)return false;}
  else if(c<0x20){char escape[6]={'\\','u','0','0',hex[c>>4],hex[c&15]};if(fwrite(escape,1,6,f)!=6)return false;}
  else if(fputc(c,f)==EOF)return false;
 }
 return fputc('"',f)!=EOF&&!ferror(f);
}
}
