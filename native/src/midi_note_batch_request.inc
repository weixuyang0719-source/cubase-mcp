struct MidiNoteBatchRequest{MidiNoteReadArgument part;int count=0;GrowVec<MidiNoteBatchItem> items;const char*error=nullptr;};   // build 45: was items[64]
static bool parseMidiNoteBatchRequest(const char*arg,MidiNoteBatchRequest&r){
 auto fail=[&](const char*e){r.error=e;return false;};if(!arg||!*arg||strlen(arg)+22>=bridge_ceiling::kWireBytes||strstr(arg,"%00"))return fail("invalid_encoded_batch_request");
 std::unordered_set<uintptr_t> seenIds;   // build 45: hashed duplicate check
 for(const unsigned char*p=(const unsigned char*)arg;*p;++p)if(*p<0x21||*p>0x7e)return fail("batch_wire_must_be_encoded_ascii");
 char selectors[4096]={};size_t used=0;bool hasNotes=false;
 for(const char*p=arg;*p;){const char*end=strchr(p,':');size_t len=end?(size_t)(end-p):strlen(p);
  if(!len)return fail("empty_batch_section");
  if(len>=6&&!strncmp(p,"notes=",6)){if(hasNotes)return fail("duplicate_batch_notes");hasNotes=true;const char*cursor=p+6;const char*finish=p+len;if(cursor==finish)return fail("empty_batch_notes");
   while(cursor<finish){if(r.count>=midiNoteBatchCap)return fail("batch_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT "_items");const char*stop=(const char*)memchr(cursor,';',finish-cursor);if(!stop)stop=finish;size_t n=stop-cursor;if(!n||n>=192)return fail("invalid_batch_item_size");char item[192]={};memcpy(item,cursor,n);char*first=strchr(item,',');if(!first)return fail("batch_item_has_no_changes");*first=0;size_t idlen=strlen(item);if(!idlen||idlen>16)return fail("invalid_batch_event_id");auto&t=r.items[r.count];
   for(size_t k=0;k<idlen;++k){char ch=item[k];int h=ch>='0'&&ch<='9'?ch-'0':ch>='a'&&ch<='f'?ch-'a'+10:ch>='A'&&ch<='F'?ch-'A'+10:-1;if(h<0)return fail("invalid_batch_event_id");t.eventId=(t.eventId<<4)|(uintptr_t)h;}if(!t.eventId)return fail("invalid_batch_event_id");if(!seenIds.insert(t.eventId).second)return fail("duplicate_batch_note");
   for(char*field=first+1;field&&*field;){char*next=strchr(field,',');if(next)*next=0;char code=*field;char*value=field+1;bool*seen=code=='p'?&t.pitch:code=='v'?&t.velocity:code=='s'?&t.move:code=='d'?&t.length:nullptr;if(!seen||*seen||!*value)return fail("invalid_duplicate_batch_field");*seen=true;char*tail=nullptr;
    if(code=='p'||code=='v'){if(strlen(value)>3)return fail("batch_integer_token_too_long");for(char*q=value;*q;++q)if(*q<'0'||*q>'9')return fail("invalid_batch_integer");long v=strtol(value,&tail,10);if(tail==value||*tail||v<0||v>127||(code=='v'&&v<1))return fail("batch_field_out_of_range_no_clipping");if(code=='p')t.pitchValue=(int)v;else t.velocityValue=(int)v;}
    else{if(strlen(value)>24)return fail("batch_time_token_too_long");for(char*q=value;*q;++q)if(!((*q>='0'&&*q<='9')||*q=='.'||*q=='e'||*q=='E'||*q=='+'||*q=='-'))return fail("batch_decimal_seconds_required");double v=strtod(value,&tail);if(tail==value||*tail||!std::isfinite(v)||v<0||v>1000000||(code=='d'&&v<=0))return fail("batch_field_out_of_range_no_clipping");if(code=='s')t.start=v;else t.duration=v;}
    if(next&&!* (next+1))return fail("empty_batch_item_field");field=next?next+1:nullptr;}
   if(!(t.move||t.length||t.pitch||t.velocity))return fail("batch_item_has_no_changes");++r.count;if(stop==finish)break;cursor=stop+1;if(cursor==finish)return fail("empty_trailing_batch_item");}
  }else if((len>=5&&!strncmp(p,"part=",5))||(len>=8&&!strncmp(p,"part_id=",8))||(len>=10&&!strncmp(p,"part_path=",10))){if(used+len+2>=sizeof(selectors))return fail("batch_part_selector_too_long");if(used)selectors[used++]=':';memcpy(selectors+used,p,len);used+=len;}
  else return fail("unknown_batch_section");if(!end)break;p=end+1;if(!*p)return fail("empty_trailing_batch_section");}
 if(!hasNotes||!r.count)return fail("batch_notes_required");if(!midiNoteReadArgument(selectors,&r.part))return fail(r.part.error);if(!(r.part.hasPart||r.part.hasPartId||r.part.hasPartPath))return fail("explicit_part_selector_required");return true;
}
