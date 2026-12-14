struct CcCurveDiagnosticRequest{char partSelector[4096]={};uintptr_t eventId=0;int family=2;const char* error=nullptr;};
static bool parseCcCurveDiagnosticRequest(const char* argument,CcCurveDiagnosticRequest& r){
 r=CcCurveDiagnosticRequest();if(!argument||!*argument){r.error="explicit_part_and_cc_event_id_required";return false;}bool hasEvent=false,hasFamily=false;size_t used=0;
 for(const char* p=argument;*p;){const char* end=strchr(p,':');size_t n=end?(size_t)(end-p):strlen(p);if(!n){r.error="empty_section";return false;}
  if(n>9&&!strncmp(p,"event_id=",9)){if(hasEvent){r.error="duplicate_event_id";return false;}size_t k=n-9;if(k>16){r.error="invalid_event_id";return false;}uintptr_t id=0;
   for(size_t i=9;i<n;++i){int h=p[i]>='0'&&p[i]<='9'?p[i]-'0':p[i]>='a'&&p[i]<='f'?p[i]-'a'+10:p[i]>='A'&&p[i]<='F'?p[i]-'A'+10:-1;if(h<0){r.error="invalid_event_id";return false;}id=(id<<4)|(uintptr_t)h;}
   if(!id){r.error="invalid_event_id";return false;}r.eventId=id;hasEvent=true;
  }else if(n>7&&!strncmp(p,"family=",7)){if(hasFamily){r.error="duplicate_family";return false;}hasFamily=true;std::string v(p+7,n-7);r.family=v=="cc"?2:v=="channel_pressure"?4:v=="pitch_bend14"?5:v=="poly_pressure"?6:0;if(!r.family){r.error="unsupported_curve_family";return false;}
  }else if((n>5&&!strncmp(p,"part=",5))||(n>8&&!strncmp(p,"part_id=",8))||(n>10&&!strncmp(p,"part_path=",10))){if(used+n+2>=sizeof(r.partSelector)){r.error="part_selector_too_long";return false;}if(used)r.partSelector[used++]=':';memcpy(r.partSelector+used,p,n);used+=n;}
  else{r.error="unknown_cc_curve_diagnostic_section";return false;}
  if(!end)break;p=end+1;if(!*p){r.error="empty_trailing_section";return false;}
 }
 if(!hasEvent||!used){r.error="explicit_part_and_cc_event_id_required";return false;}return true;
}
