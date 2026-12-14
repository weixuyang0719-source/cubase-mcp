#pragma once
// Explicit host-thread ownership. Never release from static destruction/DllMain.
template<class Ref>struct EpiReceiptReferences{
 Ref*entryReference=nullptr,*previousReference=nullptr,*historyReference=nullptr,*projectReference=nullptr;
 void releaseReferences(){auto e=entryReference,p=previousReference,h=historyReference,r=projectReference;entryReference=previousReference=historyReference=projectReference=nullptr;if(e)e->release();if(p)p->release();if(h)h->release();if(r)r->release();}
};
template<class Receipt>void epiClearRetainedReceipt(Receipt&r){r.valid=false;r.effectVerified=false;r.afterComplete=false;r.unowned=false;r.releaseReferences();}
