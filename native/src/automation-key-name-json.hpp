#pragma once
// Input is validated UTF8 from WideCharToMultiByte(WC_ERR_INVALID_CHARS).
// JSON permits literal UTF8. Only ASCII quote, backslash and controls escape.
static void automationKeyUtf8Json(FILE* output,const char* value){
    if(!value){fputs("null",output);return;}
    fputc('"',output);
    for(auto p=(const unsigned char*)value;*p;++p){
        if(*p=='"'||*p=='\\'){fputc('\\',output);fputc(*p,output);}
        else if(*p<0x20)fprintf(output,"\\u%04x",(unsigned)*p);
        else fputc(*p,output);
    }
    fputc('"',output);
}
