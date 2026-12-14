#pragma once
#include <cstdint>
namespace track_remove_confirmation_core {
struct Witness {bool authorizedContents=false,sourcePinnedInterpret=false,armed=false,attempted=false;uint32_t pid=0,thread=0;uintptr_t root=0,project=0;uint64_t request=0,plan=0;};
struct Observation {bool sameRoot=false,projectDisabled=false,newWindow=false,visibleEnabled=false,knownWindowShape=false,standardYesNoOnly=false,sameThreadProcess=false,ownerConflict=false,ownerMatchesProject=false,censusComplete=false;unsigned matchingNewModals=0;uintptr_t modal=0,yes=0,no=0;};
inline bool approve(const Witness&w,const Observation&o){return w.authorizedContents&&w.sourcePinnedInterpret&&w.armed&&!w.attempted&&w.pid&&w.thread&&w.root&&w.project&&w.request&&w.plan&&o.sameRoot&&o.projectDisabled&&o.newWindow&&o.visibleEnabled&&o.knownWindowShape&&o.standardYesNoOnly&&o.sameThreadProcess&&!o.ownerConflict&&o.ownerMatchesProject&&o.censusComplete&&o.matchingNewModals==1&&o.modal&&o.yes&&o.no&&o.yes!=o.no;}
}
