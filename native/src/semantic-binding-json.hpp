#pragma once
#include "automation-key-name-json.hpp"
static void semanticBindingEmitValidatedText(FILE*f,bool known,const char*utf8){
 known=known&&utf8;fprintf(f,",\"text_value_known\":%s,\"text_value\":",known?"true":"false");if(known)automationKeyUtf8Json(f,utf8);else fputs("null",f);
}
