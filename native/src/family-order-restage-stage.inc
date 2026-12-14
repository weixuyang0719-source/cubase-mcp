#pragma once
// Native adapter for explicit order compensation. No Submit or receipt transfer here.
// Include after delete-order-stage.inc. Caller owns ONE current generic-QI reference
// vector; desired aliases those same held objects in receiptBefore order.
// Fresh current/desired full-frame/by-ID/tie/history proofs are caller prerequisites.
static bool stageFamilyOrderRestoration(BridgeUnknown*edit,BridgeUnknown*context,const std::vector<BridgeUnknown*>&current,const std::vector<BridgeUnknown*>&desired,const unsigned char*h){
 if(current.empty()||current.size()>size_t(INT_MAX)||current.size()!=desired.size()||!midiNoteTimeEditModeZero(edit,h))return false;
 for(size_t i=0;i<current.size();++i){if(!current[i])return false;int matches=0;for(auto p:desired)matches+=p==current[i];if(matches!=1)return false;for(size_t j=0;j<i;++j)if(current[j]==current[i])return false;}
 struct Backend{BridgeUnknown*edit,*context;const std::vector<BridgeUnknown*>&current,&desired;const unsigned char*h;
  bool removeWhole(){return stageDeleteNativeBulk(edit,context,current,h);} // Compensation Undo must retain CURRENT order.
  int size(){return(int)desired.size();}bool target(int){return false;} // Add ALL in desired original order.
  bool addSurvivor(int i){if(!midiNoteTimeEditModeZero(edit,h))return false;using Add=Result(*)(void*,void*,void*);auto*g=desired[i];g->addRef();if(slot<Add>(edit,5)(edit,context,g)!=OK){g->release();return false;}return true;}
 }backend{edit,context,current,desired,h};return runDeleteOrderStage(backend);
}
