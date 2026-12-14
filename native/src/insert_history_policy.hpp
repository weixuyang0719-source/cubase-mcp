#pragma once
#include <cstdint>
// Receipts authorize only the current fresh Redo entry after our Undo.
// The old Undo boundary may have been legally evicted by the history limit.
template<class History>bool epiOwnedRedoPolicy(History&h,uintptr_t entry,const wchar_t*label){
 if(!h.profile())return false;void*redo=h.redo();
 return redo&&(uintptr_t)redo==entry&&h.supported(redo)&&h.label(redo,label,2);
}
