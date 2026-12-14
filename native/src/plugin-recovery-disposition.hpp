#pragma once
#include <stdint.h>
// The success of a completed plugin load is independent of whether its later
// compensation remains eligible. Reviewed edit domains may exclude completed
// cleanup records from conflicts; target identity checks remain with each domain.
// Activation, replacement/removal and unknown domains retain the full inventory.
namespace plugin_recovery_disposition {
enum class Kind { Instrument, Insert };
enum class EditDomain { FullInventory, OrdinaryContent, MixerAutomation, MixerRouting, MixerParameter };
inline bool independentEditDomain(EditDomain domain){
 switch(domain){
  case EditDomain::OrdinaryContent:case EditDomain::MixerAutomation:
  case EditDomain::MixerRouting:case EditDomain::MixerParameter:return true;
  default:return false;
 }
}
struct Record {
 Kind kind=Kind::Instrument;uint64_t number=0,epoch=0;uintptr_t owner=0;
 bool channelHeld=false,instanceHeld=false,verifiedAndCommitted=false,live=false;
};
struct Context {uint64_t epoch=0;uintptr_t root=0,canonicalOwner=0;};
inline bool editAdvisory(const Record&r,const Context&c,unsigned exactMatches,EditDomain domain){
 return independentEditDomain(domain)&&exactMatches==1&&c.epoch&&c.root&&c.canonicalOwner&&r.live&&r.number&&
        r.epoch==c.epoch&&r.owner==c.canonicalOwner&&r.channelHeld&&
        r.verifiedAndCommitted&&(r.kind==Kind::Instrument||r.instanceHeld);
}
inline bool ordinaryEditAdvisory(const Record&r,const Context&c,unsigned exactMatches){
 return editAdvisory(r,c,exactMatches,EditDomain::OrdinaryContent);
}
}
